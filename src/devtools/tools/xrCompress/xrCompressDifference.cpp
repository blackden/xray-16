// xrCompress -diff (M3.6 #38): copy the files of <new> that are missing from <old> or differ from
// it into <out> (patch folder). Legacy flags: -nocrc, -nobinary, -nosize; -nofileage is accepted
// and ignored, as before.

#include "xrCompress.h"

#include <cstdio>

namespace xray::devtools::compress
{
namespace
{
void print_diff_help()
{
    std::printf("xrCompress -diff <new_data> <old_data> -out <diff_result> [options]\n"
                "<new_data>, <old_data> and <diff_result> are folders\n"
                "[options]:\n"
                "  -nocrc     do not compare crc32\n"
                "  -nobinary  do not compare file contents\n"
                "  -nosize    do not compare file sizes\n");
}
} // namespace

int RunDifference(const std::vector<std::string_view>& args)
{
    std::vector<std::string_view> positional;
    std::string_view out_dir;
    archive::DiffOptions options;
    for (std::size_t i = 0; i < args.size(); ++i)
    {
        const std::string_view arg = args[i];
        if (arg == "-diff")
            continue;
        if (arg == "/?" || arg == "-h" || arg == "--help")
        {
            print_diff_help();
            return 3;
        }
        if (arg == "-out" && i + 1 < args.size())
            out_dir = args[++i];
        else if (arg == "-nocrc")
            options.check_crc = false;
        else if (arg == "-nobinary")
            options.check_binary = false;
        else if (arg == "-nosize")
            options.check_size = false;
        else if (arg == "-nofileage")
            continue;
        else if (!arg.empty() && arg.front() != '-')
            positional.push_back(arg);
    }
    if (positional.size() != 2 || out_dir.empty())
    {
        print_diff_help();
        return 3;
    }

    const std::filesystem::path new_dir(positional[0]);
    const std::filesystem::path old_dir(positional[1]);
    const std::vector<std::string> changed = archive::DiffFolders(new_dir, old_dir, options);
    std::string error;
    const std::size_t copied = archive::CopyFiles(new_dir, std::filesystem::path(out_dir), changed, error);
    std::printf("%zu of %zu changed files copied to %.*s\n", copied, changed.size(), static_cast<int>(out_dir.size()),
                out_dir.data());
    if (!error.empty())
    {
        std::fprintf(stderr, "ERROR: %s\n", error.c_str());
        return 1;
    }
    return 0;
}
} // namespace xray::devtools::compress
