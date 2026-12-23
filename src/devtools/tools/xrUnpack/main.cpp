// xrUnpack (M3.6 #38): extract or list X-Ray `.db` / `.xdb` archives (CoP / CS resources.db*,
// configs.db, xrCompress output). Ported from the legacy-gl `xrUnpack.cpp` onto
// `devtools/tools/Archive.hpp`: same reader path as the engine (chunk 1 file table, LZ-packed;
// LZO payloads), plus crc32 verification and refusal of absolute / ".." entry names.
//
//   xrUnpack <archive> <out_dir>    extract, archive-relative paths preserved
//   xrUnpack --list <archive>       print the file table

#include "devtools/tools/Archive.hpp"

#include <cstdio>
#include <cstring>

namespace
{
namespace ar = xray::devtools::archive;

void print_usage(const char* program)
{
    std::printf("Usage:\n"
                "  %s <archive.db?> <out_dir>   extract the archive into out_dir\n"
                "  %s --list <archive.db?>      print the archive file table\n",
                program, program);
}

int list_archive(const char* path)
{
    ar::Reader reader;
    std::string error;
    if (!reader.Open(path, error))
    {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 2;
    }
    std::printf("%10s %10s %10s  %s\n", "size_real", "size_compr", "crc", "name");
    unsigned long long total_real = 0, total_compressed = 0;
    for (const ar::Entry& e : reader.Entries())
    {
        std::printf("%10u %10u %10u  %s\n", e.size_real, e.size_compressed, e.crc, e.name.c_str());
        total_real += e.size_real;
        total_compressed += e.size_compressed;
    }
    std::printf("---\n%zu entries, %.1f MB real / %.1f MB compressed (%.0f%%)%s\n", reader.Entries().size(),
                static_cast<double>(total_real) / (1024.0 * 1024.0),
                static_cast<double>(total_compressed) / (1024.0 * 1024.0),
                total_real ? 100.0 * static_cast<double>(total_compressed) / static_cast<double>(total_real) : 0.0,
                reader.HeaderIni().empty() ? ", no header" : "");
    return 0;
}

int unpack_archive(const char* path, const char* out_dir)
{
    ar::UnpackStats stats;
    std::string error;
    const bool ok = ar::Unpack(path, out_dir, stats, error);
    std::printf("Unpacked %u files, %u folders (%.1f MB) from %s -> %s\n", stats.files, stats.folders,
                static_cast<double>(stats.bytes) / (1024.0 * 1024.0), path, out_dir);
    if (stats.crc_mismatches)
        std::printf("~ %u files with a crc32 mismatch (written anyway)\n", stats.crc_mismatches);
    if (!ok)
    {
        std::fprintf(stderr, "ERROR: %s (%u errors)\n", error.c_str(), stats.errors);
        return stats.files ? 3 : 2;
    }
    return 0;
}
} // namespace

int main(int argc, char* argv[])
{
    if (argc == 3 && std::strcmp(argv[1], "--list") == 0)
        return list_archive(argv[2]);
    if (argc == 3 && argv[1][0] != '-')
        return unpack_archive(argv[1], argv[2]);
    print_usage(argc > 0 ? argv[0] : "xrUnpack");
    return 1;
}
