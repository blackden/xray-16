#pragma once

// L2 `devtools` (M3.6 #38): X-Ray `.db` / `.xdb` archive writer, reader and folder diff, shared by
// `xrCompress`, `xrUnpack` and tests/devtools. Plain std::filesystem I/O (no CLocatorAPI / FS
// singleton); same on-disk format as the engine reader (`vfs/LocatorAPI.cpp` LoadArchive):
//
//   [chunk 666 header ini]?  [chunk 0: file payloads]  [chunk 1 | CompressMark: LZ-packed file table]
//   file table record: u16 size, u32 size_real, u32 size_compr, u32 crc32, char name[size - 16], u32 ptr
//
// `ptr` is an absolute file offset; size_real == size_compr means stored, otherwise LZO1X.
// Names use '\' separators; folder records end with '\' and carry no payload.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace xray::devtools::archive
{
inline constexpr std::uint32_t chunk_data = 0;
inline constexpr std::uint32_t chunk_file_table = 1;
inline constexpr std::uint32_t chunk_header = 666;                      // CFS_HeaderChunkID
inline constexpr std::uint32_t compress_mark = 1u << 31;                // CFS_CompressMark
inline constexpr std::uint64_t max_volume_size = 1900ull * 1024 * 1024; // legacy xrCompress cap
// Entry names must be shorter than this: the engine reader copies each one into a `string_path`
// (`archive_file_header::name`, vfs/LocatorAPI). 520 = 2 * MAX_PATH, the smallest `string_path` of
// any port (POSIX uses 2 * PATH_MAX), so archives stay loadable by the legacy Windows engine too.
inline constexpr std::size_t max_entry_name = 520;
// Upper bound on `size_real` of an LZO-compressed entry: Reader::Extract allocates `size_real`
// bytes up front, a corrupt header must not turn into a multi-GB allocation. Writer stores larger
// files uncompressed (stored entries are bounded by the archive size instead).
inline constexpr std::uint32_t max_unpacked_size = 512u * 1024u * 1024u;
// Upper bound on the declared unpacked size of an LZ-packed header / file-table chunk: the LZ
// decoder allocates it before decoding. A 64 MiB table is ~1M entries, far above any real archive.
inline constexpr std::uint32_t max_lz_chunk_size = 64u * 1024u * 1024u;

enum class Compression : std::uint8_t
{
    Best,  // LZO1X-999 + optimize (legacy default)
    Fast,  // LZO1X-1 (`-fast`)
    Store, // no compression at all (`-store`)
};

struct Entry
{
    std::string name;
    std::uint32_t size_real = 0;
    std::uint32_t size_compressed = 0;
    std::uint32_t crc = 0; // crc32 of the uncompressed bytes
    std::uint32_t ptr = 0;

    bool is_folder() const { return !name.empty() && (name.back() == '\\' || name.back() == '/'); }
    bool is_stored() const { return size_real == size_compressed; }
};

struct PackStats
{
    std::uint32_t files = 0;      // file records written (aliases included)
    std::uint32_t folders = 0;    // folder records
    std::uint32_t stored = 0;     // payload written as is
    std::uint32_t compressed = 0; // payload written LZO-compressed
    std::uint32_t aliased = 0;    // identical content: record points at an earlier payload
    std::uint32_t skipped = 0;    // unreadable / too large
    std::uint64_t bytes_in = 0;   // source bytes
    std::uint64_t bytes_out = 0;  // payload bytes written
};

// Relative path -> archive name: '/' -> '\', no leading separator.
std::string ToArchiveName(std::string_view relative_path);
// Archive name -> relative path ('\' -> '/').
std::filesystem::path ToRelativePath(std::string_view archive_name);
// Relative, no drive / root, no "." / ".." component: safe to join under an output folder.
bool IsSafeEntryName(std::string_view archive_name);
// Case-insensitive ASCII wildcard match: '*' any run, '?' one character.
bool MatchesPattern(std::string_view text, std::string_view pattern);
// Legacy xrCompress `testSKIP`: build products, LOD / detail / source textures, temp files.
bool IsLegacySkipped(std::string_view archive_name);
// Legacy xrCompress `testVFS`: only .xml / .ltx / .script are compressed, the rest is stored.
bool ShouldCompress(std::string_view archive_name, Compression mode);

// One archive file. Not copyable; Close() (or the destructor) finishes it.
class Writer
{
public:
    Writer();
    ~Writer();
    Writer(const Writer&) = delete;
    Writer& operator=(const Writer&) = delete;

    // `header_ini`: chunk 666 text ("[header]\r\nentry_point = ...\r\n"), empty = no header chunk.
    bool Open(const std::filesystem::path& path, std::string_view header_ini, Compression mode, std::string& error);
    bool IsOpen() const;
    void AddFolder(std::string_view archive_name); // '\' appended when missing
    bool AddFile(std::string_view archive_name, const void* data, std::size_t size, std::string& error);
    std::uint64_t DataSize() const; // payload bytes so far (volume split)
    bool Close(std::string& error);
    const PackStats& Stats() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

struct PackJob
{
    std::filesystem::path root;       // source folder
    std::vector<std::string> files;   // archive names under `root`
    std::vector<std::string> folders; // folder records, written into every volume
    std::string header_ini;           // chunk 666 text, empty = none
    Compression mode = Compression::Best;
    std::uint64_t volume_size = max_volume_size; // a new volume starts once the payload exceeds it
};

// Writes `job` into volumes `volume_path(0)`, `volume_path(1)`, ...; `written` lists them.
bool Pack(const PackJob& job, const std::function<std::filesystem::path(int)>& volume_path, PackStats& stats,
          std::vector<std::filesystem::path>& written, std::string& error);

struct ScanOptions
{
    bool recurse = true;
    bool legacy_skip = true;                   // IsLegacySkipped
    std::vector<std::string> exclude_patterns; // MatchesPattern on the extension (".ogg") or the file name
};

// Sorted archive names of files (and sub-folders, '\'-terminated) under `root / sub`; `sub` is an
// archive-form prefix ("" or "textures\").
void ScanFolder(const std::filesystem::path& root, std::string_view sub, const ScanOptions& options,
                std::vector<std::string>& files, std::vector<std::string>& folders);

class Reader
{
public:
    bool Open(const std::filesystem::path& path, std::string& error);
    const std::vector<Entry>& Entries() const { return m_entries; }
    const std::string& HeaderIni() const { return m_header; }
    std::uint64_t FileSize() const { return m_size; }
    const Entry* Find(std::string_view archive_name) const; // case-insensitive
    // Uncompressed bytes of `entry`; false on a bad range or a corrupt LZO stream.
    bool Extract(const Entry& entry, std::vector<std::uint8_t>& out, std::string& error) const;
    static bool CrcMatches(const Entry& entry, const std::vector<std::uint8_t>& data);

private:
    std::filesystem::path m_path;
    mutable std::ifstream m_file;
    std::vector<Entry> m_entries;
    std::string m_header;
    std::uint64_t m_size = 0;
};

struct UnpackStats
{
    std::uint32_t files = 0;
    std::uint32_t folders = 0;
    std::uint32_t errors = 0;         // unsafe names, corrupt payloads, write failures
    std::uint32_t crc_mismatches = 0; // written anyway (some third-party archives store crc 0)
    std::uint64_t bytes = 0;
};

// Extracts every entry under `out_dir`. false when the archive cannot be read or any entry failed
// (`error` names the first failure, `stats.errors` counts them).
bool Unpack(const std::filesystem::path& archive, const std::filesystem::path& out_dir, UnpackStats& stats,
            std::string& error);

// Legacy `xrCompress -diff`: files of `new_dir` that are missing from `old_dir` or differ from it.
struct DiffOptions
{
    bool check_size = true;   // `-nosize` turns it off
    bool check_crc = true;    // `-nocrc`
    bool check_binary = true; // `-nobinary`
};

// Sorted archive names of the changed / new files.
std::vector<std::string> DiffFolders(const std::filesystem::path& new_dir, const std::filesystem::path& old_dir,
                                     const DiffOptions& options);
// Copies `names` from `new_dir` to `out_dir` (creating folders); returns the number copied.
std::size_t CopyFiles(const std::filesystem::path& new_dir, const std::filesystem::path& out_dir,
                      const std::vector<std::string>& names, std::string& error);
} // namespace xray::devtools::archive
