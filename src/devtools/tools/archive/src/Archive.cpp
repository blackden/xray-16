// L2 `devtools` (M3.6 #38): X-Ray archive writer / reader / folder diff (see Archive.hpp).
// Ported from the legacy `xrCompress` (xrCompressor, xrCompressDifference) and the legacy-gl
// `xrUnpack`; std::filesystem instead of CLocatorAPI, POSIX and macOS alike.

#include "devtools/tools/Archive.hpp"

#include "core/xrCore.h"
#include "core/lzhuf.h"

#include <lzo/lzo1x.h>

#include <algorithm>
#include <cstring>
#include <limits>
#include <map>
#include <system_error>
#include <tuple>

namespace xray::devtools::archive
{
namespace fs = std::filesystem;

namespace
{
constexpr std::uint32_t record_fixed_size = 4 * sizeof(std::uint32_t); // size_real, size_compr, crc, ptr
constexpr std::uint64_t u32_limit = std::numeric_limits<std::uint32_t>::max();

char ascii_lower(char c)
{
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

bool iequals(std::string_view a, std::string_view b)
{
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return ascii_lower(x) == ascii_lower(y); });
}

bool contains(std::string_view haystack, std::string_view needle)
{
    return haystack.find(needle) != std::string_view::npos;
}

bool ends_with(std::string_view s, std::string_view tail)
{
    return s.size() >= tail.size() && s.substr(s.size() - tail.size()) == tail;
}

// `_splitpath` of the legacy tool: file name without extension + extension with its dot.
void split_name(std::string_view archive_name, std::string_view& stem, std::string_view& ext)
{
    const std::size_t slash = archive_name.find_last_of("\\/");
    const std::string_view file = slash == std::string_view::npos ? archive_name : archive_name.substr(slash + 1);
    const std::size_t dot = file.rfind('.');
    stem = dot == std::string_view::npos ? file : file.substr(0, dot);
    ext = dot == std::string_view::npos ? std::string_view() : file.substr(dot);
}

bool ext_in(std::string_view ext, std::initializer_list<std::string_view> list)
{
    return std::any_of(list.begin(), list.end(), [ext](std::string_view e) { return iequals(ext, e); });
}

// Names the legacy CLocatorAPI scan ignored (VCS / OS litter).
bool is_ignored_name(const std::string& name)
{
    return name == ".svn" || name == ".git" || name == ".vs" || name == "Thumbs.db" || name == ".DS_Store";
}

std::uint64_t fnv1a(const void* data, std::size_t size)
{
    std::uint64_t hash = 14695981039346656037ull;
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    for (std::size_t i = 0; i < size; ++i)
    {
        hash ^= bytes[i];
        hash *= 1099511628211ull;
    }
    return hash;
}

std::uint32_t crc_of(const void* data, std::size_t size)
{
    return crc32(data, static_cast<u32>(size));
}

bool read_file(const fs::path& path, std::vector<std::uint8_t>& out)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return false;
    std::error_code ec;
    const std::uintmax_t size = fs::file_size(path, ec);
    if (ec)
        return false;
    out.resize(static_cast<std::size_t>(size));
    if (size != 0 && !in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(size)))
        return false;
    return true;
}

void put_u16(std::vector<std::uint8_t>& out, std::uint16_t v)
{
    out.push_back(static_cast<std::uint8_t>(v));
    out.push_back(static_cast<std::uint8_t>(v >> 8));
}

void put_u32(std::vector<std::uint8_t>& out, std::uint32_t v)
{
    for (int shift = 0; shift < 32; shift += 8)
        out.push_back(static_cast<std::uint8_t>(v >> shift));
}

std::uint32_t get_u32(const std::uint8_t* p)
{
    return static_cast<std::uint32_t>(p[0]) | static_cast<std::uint32_t>(p[1]) << 8 |
           static_cast<std::uint32_t>(p[2]) << 16 | static_cast<std::uint32_t>(p[3]) << 24;
}

void write_u32(std::ofstream& out, std::uint32_t v)
{
    std::vector<std::uint8_t> bytes;
    put_u32(bytes, v);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

bool parse_table(const std::vector<std::uint8_t>& raw, std::vector<Entry>& entries, std::string& error)
{
    std::size_t pos = 0;
    while (pos < raw.size())
    {
        if (raw.size() - pos < 2)
        {
            error = "file table: truncated record header";
            return false;
        }
        const std::size_t size = static_cast<std::size_t>(raw[pos]) | static_cast<std::size_t>(raw[pos + 1]) << 8;
        pos += 2;
        if (size < record_fixed_size || raw.size() - pos < size)
        {
            error = "file table: bad record size";
            return false;
        }
        const std::uint8_t* p = raw.data() + pos;
        const std::size_t name_length = size - record_fixed_size;
        if (name_length >= max_entry_name)
        {
            error = "file table: entry name of " + std::to_string(name_length) + " chars (limit " +
                    std::to_string(max_entry_name - 1) + ")";
            return false;
        }
        Entry e;
        e.size_real = get_u32(p);
        e.size_compressed = get_u32(p + 4);
        e.crc = get_u32(p + 8);
        e.name.assign(reinterpret_cast<const char*>(p + 12), name_length);
        e.ptr = get_u32(p + 12 + name_length);
        entries.push_back(std::move(e));
        pos += size;
    }
    return true;
}
} // namespace

std::string ToArchiveName(std::string_view relative_path)
{
    std::string out(relative_path);
    std::replace(out.begin(), out.end(), '/', '\\');
    const std::size_t first = out.find_first_not_of('\\');
    out.erase(0, first == std::string::npos ? out.size() : first);
    return out;
}

fs::path ToRelativePath(std::string_view archive_name)
{
    std::string out(archive_name);
    std::replace(out.begin(), out.end(), '\\', '/');
    return fs::path(out);
}

bool IsSafeEntryName(std::string_view archive_name)
{
    if (archive_name.empty() || archive_name.front() == '\\' || archive_name.front() == '/' ||
        contains(archive_name, ":"))
    {
        return false;
    }
    std::size_t start = 0;
    while (start <= archive_name.size())
    {
        const std::size_t end = archive_name.find_first_of("\\/", start);
        const std::string_view part = archive_name.substr(start, end == std::string_view::npos ? end : end - start);
        if (part == "." || part == "..")
            return false;
        if (end == std::string_view::npos)
            break;
        start = end + 1;
    }
    return true;
}

bool MatchesPattern(std::string_view text, std::string_view pattern)
{
    // Iterative wildcard match with single-star backtracking.
    std::size_t t = 0, p = 0;
    std::size_t star = std::string_view::npos, star_t = 0;
    while (t < text.size())
    {
        if (p < pattern.size() && (pattern[p] == '?' || ascii_lower(pattern[p]) == ascii_lower(text[t])))
        {
            ++t;
            ++p;
        }
        else if (p < pattern.size() && pattern[p] == '*')
        {
            star = p++;
            star_t = t;
        }
        else if (star != std::string_view::npos)
        {
            p = star + 1;
            t = ++star_t;
        }
        else
            return false;
    }
    while (p < pattern.size() && pattern[p] == '*')
        ++p;
    return p == pattern.size();
}

bool IsLegacySkipped(std::string_view name)
{
    std::string_view stem, ext;
    split_name(name, stem, ext);

    if (contains(name, "textures\\lod\\") || contains(name, "textures\\det\\"))
        return true;
    if (!iequals(ext, ".thm") && contains(name, "textures\\terrain\\terrain_") && !ends_with(stem, "_mask"))
        return true;
    if (contains(name, "textures\\") && ends_with(stem, "_nmap") && !contains(stem, "water_flowing_nmap"))
        return true;

    if (iequals(stem, "build"))
    {
        if (ext_in(ext, {".aimap", ".cform", ".details", ".prj"}))
            return true;
        if (iequals(ext, ".lights"))
            return false;
    }
    if (iequals(stem, "do_light") && iequals(ext, ".ltx"))
        return true;
    if (ext_in(ext, {".txt", ".tga", ".db", ".smf", ".vcproj", ".sln", ".old", ".rc"}))
        return true;
    // Editor backups / temp files: ".~xx", "._xx".
    return ext.size() > 1 && (ext[1] == '~' || ext[1] == '_');
}

bool ShouldCompress(std::string_view archive_name, Compression mode)
{
    if (mode == Compression::Store)
        return false;
    std::string_view stem, ext;
    split_name(archive_name, stem, ext);
    return ext_in(ext, {".xml", ".ltx", ".script"});
}

// ---------------------------------------------------------------------------------------------
// Writer

struct Writer::Impl
{
    std::ofstream file;
    Compression mode = Compression::Best;
    PackStats stats;
    std::vector<Entry> entries;
    std::map<std::tuple<std::uint32_t, std::uint32_t, std::uint64_t>, std::size_t> aliases; // size, crc, fnv
    std::uint64_t data_size_pos = 0; // offset of chunk 0's size field
    std::uint64_t data_start = 0;
    std::vector<std::uint8_t> work;    // LZO work memory
    std::vector<std::uint8_t> packed;  // compressed payload scratch
    std::vector<std::uint8_t> scratch; // lzo1x_optimize output
    bool open = false;

    std::uint64_t Tell() { return static_cast<std::uint64_t>(file.tellp()); }
};

Writer::Writer() : m_impl(std::make_unique<Impl>()) {}

Writer::~Writer()
{
    if (IsOpen())
    {
        std::string ignored;
        Close(ignored);
    }
}

bool Writer::IsOpen() const
{
    return m_impl->open;
}

const PackStats& Writer::Stats() const
{
    return m_impl->stats;
}

std::uint64_t Writer::DataSize() const
{
    return m_impl->open ? m_impl->Tell() - m_impl->data_start : 0;
}

bool Writer::Open(const fs::path& path, std::string_view header_ini, Compression mode, std::string& error)
{
    Impl& d = *m_impl;
    if (d.open)
    {
        error = "archive writer already open";
        return false;
    }
    if (lzo_init() != LZO_E_OK)
    {
        error = "lzo_init failed";
        return false;
    }
    d = Impl{};
    d.mode = mode;
    d.file.open(path, std::ios::binary | std::ios::trunc | std::ios::out);
    if (!d.file)
    {
        error = "cannot create " + path.string();
        return false;
    }
    if (!header_ini.empty())
    {
        write_u32(d.file, chunk_header);
        write_u32(d.file, static_cast<std::uint32_t>(header_ini.size()));
        d.file.write(header_ini.data(), static_cast<std::streamsize>(header_ini.size()));
    }
    write_u32(d.file, chunk_data);
    d.data_size_pos = d.Tell();
    write_u32(d.file, 0); // patched by Close()
    d.data_start = d.Tell();
    if (!d.file)
    {
        error = "cannot write " + path.string();
        return false;
    }
    d.open = true;
    return true;
}

void Writer::AddFolder(std::string_view archive_name)
{
    Impl& d = *m_impl;
    if (!d.open)
        return;
    Entry e;
    e.name = ToArchiveName(archive_name);
    if (!e.is_folder())
        e.name += '\\';
    if (e.name.size() >= max_entry_name)
    {
        ++d.stats.skipped; // the engine reader would overflow its string_path (see max_entry_name)
        return;
    }
    d.entries.push_back(std::move(e));
    ++d.stats.folders;
}

bool Writer::AddFile(std::string_view archive_name, const void* data, std::size_t size, std::string& error)
{
    Impl& d = *m_impl;
    if (!d.open)
    {
        error = "archive writer is not open";
        return false;
    }
    const std::string name = ToArchiveName(archive_name);
    const std::uint64_t offset = d.Tell();
    if (size > u32_limit || offset + size > u32_limit)
    {
        error = name + ": archive offsets are 32-bit, split into volumes (-max_size)";
        return false;
    }
    if (name.size() >= max_entry_name)
    {
        error = name + ": name too long (" + std::to_string(name.size()) + " >= " + std::to_string(max_entry_name) +
                " chars, the engine reader copies it into string_path)";
        return false;
    }

    const auto size32 = static_cast<std::uint32_t>(size);
    const std::uint32_t crc = crc_of(data, size);
    const auto key = std::make_tuple(size32, crc, fnv1a(data, size));
    d.stats.bytes_in += size;
    ++d.stats.files;

    // Identical content: point at the earlier payload (crc32 + 64-bit FNV-1a, no second read).
    if (const auto it = d.aliases.find(key); it != d.aliases.end())
    {
        Entry alias = d.entries[it->second];
        alias.name = name;
        d.entries.push_back(std::move(alias));
        ++d.stats.aliased;
        return true;
    }

    const auto* payload = static_cast<const std::uint8_t*>(data);
    std::uint32_t stored_size = size32;
    if (size != 0 && size <= max_unpacked_size && ShouldCompress(name, d.mode))
    {
        d.packed.resize(size + size / 16 + 64 + 3); // LZO1X worst case
        lzo_uint packed_size = 0;
        int result = LZO_E_OK;
        if (d.mode == Compression::Best)
        {
            d.work.resize(LZO1X_999_MEM_COMPRESS);
            result = lzo1x_999_compress(payload, size, d.packed.data(), &packed_size, d.work.data());
            if (result == LZO_E_OK)
            {
                d.scratch.resize(size);
                lzo_uint check = size;
                result = lzo1x_optimize(d.packed.data(), packed_size, d.scratch.data(), &check, nullptr);
                if (result == LZO_E_OK && check != size)
                    result = LZO_E_ERROR;
            }
        }
        else
        {
            d.work.resize(LZO1X_1_MEM_COMPRESS);
            result = lzo1x_1_compress(payload, size, d.packed.data(), &packed_size, d.work.data());
        }
        if (result != LZO_E_OK)
        {
            error = name + ": LZO compression failed";
            return false;
        }
        // Legacy rule: keep the compressed form only when it saves more than 16 bytes, so
        // size_real == size_compr always means "stored".
        if (packed_size + 16 < size)
        {
            payload = d.packed.data();
            stored_size = static_cast<std::uint32_t>(packed_size);
        }
    }

    d.file.write(reinterpret_cast<const char*>(payload), stored_size);
    if (!d.file)
    {
        error = name + ": write failed";
        return false;
    }
    if (stored_size == size32)
        ++d.stats.stored;
    else
        ++d.stats.compressed;
    d.stats.bytes_out += stored_size;

    Entry e;
    e.name = name;
    e.size_real = size32;
    e.size_compressed = stored_size;
    e.crc = crc;
    e.ptr = static_cast<std::uint32_t>(offset);
    d.aliases.emplace(key, d.entries.size());
    d.entries.push_back(std::move(e));
    return true;
}

bool Writer::Close(std::string& error)
{
    Impl& d = *m_impl;
    if (!d.open)
        return true;
    d.open = false;

    const std::uint64_t data_end = d.Tell();
    const std::uint64_t data_size = data_end - d.data_start;
    if (data_size > u32_limit)
    {
        error = "data chunk exceeds 4 GiB";
        return false;
    }
    d.file.seekp(static_cast<std::streamoff>(d.data_size_pos));
    write_u32(d.file, static_cast<std::uint32_t>(data_size));
    d.file.seekp(static_cast<std::streamoff>(data_end));

    std::vector<std::uint8_t> table;
    for (const Entry& e : d.entries)
    {
        put_u16(table, static_cast<std::uint16_t>(e.name.size() + record_fixed_size));
        put_u32(table, e.size_real);
        put_u32(table, e.size_compressed);
        put_u32(table, e.crc);
        table.insert(table.end(), e.name.begin(), e.name.end());
        put_u32(table, e.ptr);
    }

    if (table.empty())
    {
        write_u32(d.file, chunk_file_table);
        write_u32(d.file, 0);
    }
    else
    {
        u8* packed = nullptr;
        size_t packed_size = 0;
        _compressLZ(&packed, &packed_size, table.data(), table.size());
        write_u32(d.file, chunk_file_table | compress_mark);
        write_u32(d.file, static_cast<std::uint32_t>(packed_size));
        d.file.write(reinterpret_cast<const char*>(packed), static_cast<std::streamsize>(packed_size));
        xr_free(packed);
    }
    d.file.close();
    if (d.file.fail())
    {
        error = "archive write failed";
        return false;
    }
    return true;
}

bool Pack(const PackJob& job, const std::function<fs::path(int)>& volume_path, PackStats& stats,
          std::vector<fs::path>& written, std::string& error)
{
    stats = {};
    written.clear();
    Writer writer;
    int volume = 0;

    const auto open_volume = [&]
    {
        const fs::path path = volume_path(volume++);
        if (!writer.Open(path, job.header_ini, job.mode, error))
            return false;
        for (const std::string& folder : job.folders)
            writer.AddFolder(folder);
        written.push_back(path);
        return true;
    };
    const auto close_volume = [&]
    {
        const PackStats s = writer.Stats();
        const bool ok = writer.Close(error);
        stats.files += s.files;
        stats.folders += s.folders;
        stats.stored += s.stored;
        stats.compressed += s.compressed;
        stats.aliased += s.aliased;
        stats.bytes_in += s.bytes_in;
        stats.bytes_out += s.bytes_out;
        return ok;
    };

    if (!open_volume())
        return false;
    std::vector<std::uint8_t> data;
    for (const std::string& name : job.files)
    {
        if (writer.DataSize() > job.volume_size && !(close_volume() && open_volume()))
            return false;
        if (!read_file(job.root / ToRelativePath(name), data))
        {
            ++stats.skipped; // legacy "CAN'T OPEN": reported, not fatal
            continue;
        }
        if (!writer.AddFile(name, data.data(), data.size(), error))
        {
            close_volume();
            return false;
        }
    }
    return close_volume();
}

void ScanFolder(const fs::path& root, std::string_view sub, const ScanOptions& options, std::vector<std::string>& files,
                std::vector<std::string>& folders)
{
    std::error_code ec;
    const fs::path base = root / ToRelativePath(sub);
    if (!fs::is_directory(base, ec))
        return;

    const auto excluded = [&options](std::string_view name)
    {
        std::string_view stem, ext;
        split_name(name, stem, ext);
        const std::size_t slash = name.find_last_of('\\');
        const std::string_view file = slash == std::string_view::npos ? name : name.substr(slash + 1);
        return std::any_of(options.exclude_patterns.begin(), options.exclude_patterns.end(),
                           [&](const std::string& p) { return MatchesPattern(ext, p) || MatchesPattern(file, p); });
    };
    // Returns false for entries whose subtree must not be visited.
    const auto visit = [&](const fs::directory_entry& entry)
    {
        if (is_ignored_name(entry.path().filename().string()))
            return false;
        const std::string name = ToArchiveName(entry.path().lexically_relative(root).generic_string());
        std::error_code type_ec;
        if (entry.is_directory(type_ec))
        {
            folders.push_back(name + '\\');
            return true;
        }
        if (entry.is_regular_file(type_ec) && !(options.legacy_skip && IsLegacySkipped(name)) && !excluded(name))
            files.push_back(name);
        return true;
    };

    if (options.recurse)
    {
        fs::recursive_directory_iterator it(base, fs::directory_options::skip_permission_denied, ec);
        for (const fs::recursive_directory_iterator end; !ec && it != end; it.increment(ec))
        {
            if (!visit(*it))
                it.disable_recursion_pending();
        }
    }
    else
    {
        fs::directory_iterator it(base, fs::directory_options::skip_permission_denied, ec);
        for (const fs::directory_iterator end; !ec && it != end; it.increment(ec))
            visit(*it);
    }
    std::sort(files.begin(), files.end());
    std::sort(folders.begin(), folders.end());
}

// ---------------------------------------------------------------------------------------------
// Reader

bool Reader::Open(const fs::path& path, std::string& error)
{
    m_entries.clear();
    m_header.clear();
    m_path = path;
    m_file.close();
    m_file.clear();
    m_file.open(path, std::ios::binary);
    std::error_code ec;
    m_size = fs::file_size(path, ec);
    if (!m_file || ec)
    {
        error = "cannot open " + path.string();
        return false;
    }

    bool has_table = false;
    std::uint64_t pos = 0;
    while (m_size - pos >= 8)
    {
        std::uint8_t head[8];
        m_file.seekg(static_cast<std::streamoff>(pos));
        if (!m_file.read(reinterpret_cast<char*>(head), sizeof(head)))
            break;
        const std::uint32_t id = get_u32(head);
        const std::uint32_t size = get_u32(head + 4);
        pos += 8;
        if (size > m_size - pos)
        {
            error = path.string() + ": truncated chunk " + std::to_string(id & ~compress_mark);
            return false;
        }
        const std::uint32_t kind = id & ~compress_mark;
        if (kind == chunk_header || kind == chunk_file_table)
        {
            std::vector<std::uint8_t> raw(size);
            if (size != 0 && !m_file.read(reinterpret_cast<char*>(raw.data()), size))
            {
                error = path.string() + ": read failed";
                return false;
            }
            if ((id & compress_mark) && size != 0)
            {
                // The LZ stream starts with its u32 unpacked size; Decode() allocates it up front
                // and its own check compares it as int (0x80000000+ passes). Bound it here, unsigned.
                // Not by the archive size: a table of folders / empty files / aliases unpacks to
                // more than the archive itself.
                const std::uint32_t declared_size = raw.size() >= 4 ? get_u32(raw.data()) : 0;
                if (declared_size == 0 || declared_size > max_lz_chunk_size)
                {
                    error = path.string() + ": corrupt LZ chunk " + std::to_string(kind) + " (declared size " +
                            std::to_string(declared_size) + ", limit " + std::to_string(max_lz_chunk_size) + ")";
                    return false;
                }
                u8* unpacked = nullptr;
                size_t unpacked_size = 0;
                if (!_decompressLZ(&unpacked, &unpacked_size, raw.data(), raw.size(),
                                   static_cast<size_t>(max_lz_chunk_size)))
                {
                    xr_free(unpacked);
                    error = path.string() + ": corrupt LZ chunk " + std::to_string(kind);
                    return false;
                }
                raw.assign(unpacked, unpacked + unpacked_size);
                xr_free(unpacked);
            }
            if (kind == chunk_header)
                m_header.assign(raw.begin(), raw.end());
            else
            {
                if (!parse_table(raw, m_entries, error))
                {
                    error = path.string() + ": " + error;
                    return false;
                }
                has_table = true;
            }
        }
        pos += size;
    }
    if (!has_table)
    {
        error = path.string() + ": file table (chunk 1) not found";
        return false;
    }
    return true;
}

const Entry* Reader::Find(std::string_view archive_name) const
{
    const std::string wanted = ToArchiveName(archive_name);
    const auto it =
        std::find_if(m_entries.begin(), m_entries.end(), [&wanted](const Entry& e) { return iequals(e.name, wanted); });
    return it != m_entries.end() ? &*it : nullptr;
}

bool Reader::Extract(const Entry& entry, std::vector<std::uint8_t>& out, std::string& error) const
{
    out.clear();
    if (entry.is_folder())
        return true;
    if (static_cast<std::uint64_t>(entry.ptr) + entry.size_compressed > m_size)
    {
        error = entry.name + ": payload outside the archive";
        return false;
    }
    // Stored entries (size_real == size_compr) are bounded by the range check above; a compressed
    // one allocates size_real before LZO runs, so a corrupt header is capped here.
    if (!entry.is_stored() && entry.size_real > max_unpacked_size)
    {
        error = entry.name + ": size_real " + std::to_string(entry.size_real) + " exceeds " +
                std::to_string(max_unpacked_size) + " bytes (corrupt header?)";
        return false;
    }
    std::vector<std::uint8_t> raw(entry.size_compressed);
    m_file.clear();
    m_file.seekg(static_cast<std::streamoff>(entry.ptr));
    if (!raw.empty() && !m_file.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(raw.size())))
    {
        error = entry.name + ": read failed";
        return false;
    }
    if (entry.is_stored())
    {
        out = std::move(raw);
        return true;
    }
    out.resize(entry.size_real);
    lzo_uint out_size = entry.size_real;
    const int result = lzo1x_decompress_safe(raw.data(), raw.size(), out.data(), &out_size, nullptr);
    if (result != LZO_E_OK || out_size != entry.size_real)
    {
        out.clear();
        error = entry.name + ": corrupt LZO payload";
        return false;
    }
    return true;
}

bool Reader::CrcMatches(const Entry& entry, const std::vector<std::uint8_t>& data)
{
    return crc_of(data.data(), data.size()) == entry.crc;
}

bool Unpack(const fs::path& archive, const fs::path& out_dir, UnpackStats& stats, std::string& error)
{
    stats = {};
    Reader reader;
    if (!reader.Open(archive, error))
        return false;
    std::error_code ec;
    fs::create_directories(out_dir, ec);
    if (ec)
    {
        error = "cannot create " + out_dir.string();
        return false;
    }

    std::string first_error;
    const auto fail = [&](std::string message)
    {
        ++stats.errors;
        if (first_error.empty())
            first_error = std::move(message);
    };
    std::vector<std::uint8_t> data;
    for (const Entry& entry : reader.Entries())
    {
        if (!IsSafeEntryName(entry.name))
        {
            fail("unsafe entry name: " + entry.name);
            continue;
        }
        const fs::path target = out_dir / ToRelativePath(entry.name);
        if (entry.is_folder())
        {
            fs::create_directories(target, ec);
            ++stats.folders;
            continue;
        }
        std::string extract_error;
        if (!reader.Extract(entry, data, extract_error))
        {
            fail(extract_error);
            continue;
        }
        if (!Reader::CrcMatches(entry, data))
            ++stats.crc_mismatches;
        fs::create_directories(target.parent_path(), ec);
        std::ofstream out(target, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        if (!out)
        {
            fail("cannot write " + target.string());
            continue;
        }
        ++stats.files;
        stats.bytes += data.size();
    }
    if (stats.errors != 0)
    {
        error = first_error;
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------------------------
// Folder diff (legacy `xrCompress -diff`)

std::vector<std::string> DiffFolders(const fs::path& new_dir, const fs::path& old_dir, const DiffOptions& options)
{
    ScanOptions scan;
    scan.legacy_skip = false;
    std::vector<std::string> files, folders;
    ScanFolder(new_dir, "", scan, files, folders);

    std::vector<std::string> changed;
    std::vector<std::uint8_t> a, b;
    for (const std::string& name : files)
    {
        const fs::path rel = ToRelativePath(name);
        const fs::path old_file = old_dir / rel;
        std::error_code ec;
        if (!fs::is_regular_file(old_file, ec))
        {
            changed.push_back(name);
            continue;
        }
        if (options.check_size && fs::file_size(new_dir / rel, ec) != fs::file_size(old_file, ec))
        {
            changed.push_back(name);
            continue;
        }
        if (!options.check_crc && !options.check_binary)
            continue;
        if (!read_file(new_dir / rel, a) || !read_file(old_file, b))
        {
            changed.push_back(name);
            continue;
        }
        const bool crc_differs = options.check_crc && crc_of(a.data(), a.size()) != crc_of(b.data(), b.size());
        const bool bytes_differ = options.check_binary && a != b;
        if (crc_differs || bytes_differ)
            changed.push_back(name);
    }
    return changed;
}

std::size_t CopyFiles(const fs::path& new_dir, const fs::path& out_dir, const std::vector<std::string>& names,
                      std::string& error)
{
    std::size_t copied = 0;
    for (const std::string& name : names)
    {
        if (!IsSafeEntryName(name))
        {
            if (error.empty())
                error = "unsafe name: " + name;
            continue;
        }
        const fs::path rel = ToRelativePath(name);
        const fs::path target = out_dir / rel;
        std::error_code ec;
        fs::create_directories(target.parent_path(), ec);
        if (!ec)
            fs::copy_file(new_dir / rel, target, fs::copy_options::overwrite_existing, ec);
        if (ec)
        {
            if (error.empty())
                error = "cannot copy " + name + ": " + ec.message();
            continue;
        }
        ++copied;
    }
    return copied;
}
} // namespace xray::devtools::archive
