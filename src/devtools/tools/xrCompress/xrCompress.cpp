// xrCompress (M3.6 #38): pack a game folder into X-Ray `.db` / `.xdb` volumes.

#include "xrCompress.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <set>

namespace xray::devtools::compress
{
namespace fs = std::filesystem;
namespace ar = archive;

namespace
{
char ascii_lower(char c)
{
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

bool iequals(std::string_view a, std::string_view b)
{
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return ascii_lower(x) == ascii_lower(y); });
}

std::string_view trim(std::string_view s)
{
    const std::size_t first = s.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos)
        return {};
    const std::size_t last = s.find_last_not_of(" \t\r\n");
    return s.substr(first, last - first + 1);
}

std::string unquote(std::string_view s)
{
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"')
        s = s.substr(1, s.size() - 2);
    return std::string(s);
}

// Archive-form folder prefix: '\' separators, trailing '\', "" for the root (".\" / ".").
std::string folder_prefix(std::string_view key)
{
    std::string path = ar::ToArchiveName(key);
    if (path == "." || path == ".\\")
        return {};
    if (!path.empty() && path.back() != '\\')
        path += '\\';
    return path;
}

enum class FolderRule
{
    Accepted,
    ExcludedSelf, // excluded, sub-folders still visited (exclude rule = false)
    ExcludedTree, // excluded with every sub-folder (exclude rule = true)
};

struct ExcludeRule
{
    std::string path;
    bool tree;
};

FolderRule check_folder(const std::vector<ExcludeRule>& rules, std::string_view path)
{
    for (const ExcludeRule& rule : rules)
    {
        if (rule.tree && path.substr(0, rule.path.size()) == rule.path)
            return FolderRule::ExcludedTree;
        if (!rule.tree && path == rule.path)
            return FolderRule::ExcludedSelf;
    }
    return FolderRule::Accepted;
}

// Files directly inside `folder` (archive form), legacy skip + exclude patterns applied.
void gather_files(const fs::path& root, std::string_view folder, const ar::ScanOptions& base,
                  std::vector<std::string>& files)
{
    ar::ScanOptions options = base;
    options.recurse = false;
    std::vector<std::string> folders;
    ar::ScanFolder(root, folder, options, files, folders);
}

std::string header_text(const LtxSection& section)
{
    // Same bytes as the legacy IWriter::w_string loop: "[header]\r\nkey = value\r\n..."
    std::string text = "[" + section.name + "]\r\n";
    for (const auto& [key, value] : section.lines)
        text += key + " = " + value + "\r\n";
    return text;
}

void finalize(ar::PackJob& job)
{
    std::sort(job.files.begin(), job.files.end());
    job.files.erase(std::unique(job.files.begin(), job.files.end()), job.files.end());
    std::sort(job.folders.begin(), job.folders.end());
    job.folders.erase(std::unique(job.folders.begin(), job.folders.end()), job.folders.end());
}
} // namespace

const LtxSection* Ltx::Find(std::string_view name) const
{
    const auto it =
        std::find_if(sections.begin(), sections.end(), [name](const LtxSection& s) { return iequals(s.name, name); });
    return it != sections.end() ? &*it : nullptr;
}

bool ParseLtx(std::string_view text, Ltx& out)
{
    out.sections.clear();
    LtxSection* current = nullptr;
    std::size_t pos = 0;
    while (pos < text.size())
    {
        const std::size_t eol = text.find('\n', pos);
        std::string_view line = text.substr(pos, eol == std::string_view::npos ? std::string_view::npos : eol - pos);
        pos = eol == std::string_view::npos ? text.size() : eol + 1;

        const std::size_t comment = std::min(line.find(';'), line.find("//"));
        if (comment != std::string_view::npos)
            line = line.substr(0, comment);
        line = trim(line);
        if (line.empty())
            continue;

        if (line.front() == '[')
        {
            const std::size_t close = line.find(']');
            if (close == std::string_view::npos)
                return false;
            out.sections.push_back({std::string(trim(line.substr(1, close - 1))), {}});
            current = &out.sections.back();
            continue;
        }
        if (!current)
            return false; // key outside a section
        const std::size_t eq = line.find('=');
        const std::string_view key = trim(line.substr(0, eq));
        const std::string_view value = eq == std::string_view::npos ? std::string_view() : trim(line.substr(eq + 1));
        current->lines.emplace_back(std::string(key), unquote(value));
    }
    return true;
}

bool LoadLtx(const fs::path& path, Ltx& out, std::string& error)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
    {
        error = "cannot open " + path.string();
        return false;
    }
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (!ParseLtx(text, out))
    {
        error = path.string() + ": malformed LTX";
        return false;
    }
    return true;
}

bool LtxBool(std::string_view value)
{
    return iequals(value, "on") || iequals(value, "yes") || iequals(value, "true") || value == "1";
}

void BuildLtxJob(const fs::path& root, const Ltx& ltx, ar::PackJob& job)
{
    job.root = root;
    ar::ScanOptions base;
    if (const LtxSection* options = ltx.Find("options"))
    {
        for (const auto& [key, value] : options->lines)
        {
            if (key != "exclude_exts")
                continue;
            std::size_t start = 0;
            while (start <= value.size())
            {
                const std::size_t comma = value.find(',', start);
                const std::string_view item =
                    trim(std::string_view(value).substr(start, comma == std::string::npos ? comma : comma - start));
                if (!item.empty())
                    base.exclude_patterns.emplace_back(item);
                if (comma == std::string::npos)
                    break;
                start = comma + 1;
            }
        }
    }

    std::vector<ExcludeRule> rules;
    if (const LtxSection* exclude = ltx.Find("exclude_folders"))
    {
        for (const auto& [key, value] : exclude->lines)
            rules.push_back({folder_prefix(key), LtxBool(value)});
    }

    if (const LtxSection* include = ltx.Find("include_folders"))
    {
        for (const auto& [key, value] : include->lines)
        {
            const bool recurse = LtxBool(value);
            const std::string path = folder_prefix(key);
            const FolderRule rule = check_folder(rules, path);
            if (rule == FolderRule::ExcludedTree)
            {
                std::printf("-F: %s\n", path.c_str());
                continue;
            }
            if (rule == FolderRule::Accepted)
                gather_files(root, path, base, job.files);

            ar::ScanOptions list = base;
            list.recurse = recurse;
            std::vector<std::string> ignored, folders;
            ar::ScanFolder(root, path, list, ignored, folders);
            for (const std::string& folder : folders)
            {
                if (check_folder(rules, folder) != FolderRule::Accepted)
                {
                    std::printf("-F: %s\n", folder.c_str());
                    continue;
                }
                job.folders.push_back(folder);
                if (recurse)
                    gather_files(root, folder, base, job.files);
            }
        }
    }

    if (const LtxSection* include = ltx.Find("include_files"))
    {
        for (const auto& [key, value] : include->lines)
        {
            const std::string name = ar::ToArchiveName(key);
            if (!ar::IsLegacySkipped(name))
                job.files.push_back(name);
        }
    }

    if (const LtxSection* header = ltx.Find("header"))
        job.header_ini = header_text(*header);
    finalize(job);
}

void BuildFolderJob(const fs::path& root, ar::PackJob& job)
{
    job.root = root;
    ar::ScanFolder(root, "", ar::ScanOptions{}, job.files, job.folders);
    finalize(job);
}

fs::path VolumePath(const Options& options, int index)
{
    if (!options.filename.empty())
        return fs::path(options.filename + (index > 0 ? std::to_string(index) : std::string()));
    std::string target = options.target.string();
    while (target.size() > 1 && (target.back() == '/' || target.back() == '\\'))
        target.pop_back();
    return fs::path(target + (options.xdb ? ".xdb" : ".pack_#") + std::to_string(index));
}

int RunCompress(const Options& options)
{
    std::error_code ec;
    if (!fs::is_directory(options.target, ec))
    {
        std::fprintf(stderr, "ERROR: folder not found: %s\n", options.target.string().c_str());
        return 1;
    }

    ar::PackJob job;
    job.mode = options.store ? ar::Compression::Store : (options.fast ? ar::Compression::Fast : ar::Compression::Best);
    job.volume_size = std::min(options.max_size, ar::max_volume_size);

    std::string error;
    if (!options.ltx.empty())
    {
        Ltx ltx;
        if (!LoadLtx(options.ltx, ltx, error))
        {
            std::fprintf(stderr, "ERROR: %s\n", error.c_str());
            return 1;
        }
        std::printf("Processing LTX %s...\n", options.ltx.string().c_str());
        BuildLtxJob(options.target, ltx, job);
    }
    else
    {
        BuildFolderJob(options.target, job);
        if (!options.header.empty())
        {
            std::ifstream in(options.header, std::ios::binary);
            if (!in)
            {
                std::fprintf(stderr, "ERROR: cannot open header %s\n", options.header.string().c_str());
                return 1;
            }
            job.header_ini.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }
    }
    if (job.files.empty())
    {
        std::fprintf(stderr, "ERROR: nothing to pack in %s\n", options.target.string().c_str());
        return 1;
    }
    if (job.header_ini.empty())
        std::printf("...Pack header not found\n");

    const auto started = std::chrono::steady_clock::now();
    ar::PackStats stats;
    std::vector<fs::path> volumes;
    const bool ok = ar::Pack(job, [&options](int index) { return VolumePath(options, index); }, stats, volumes, error);
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();

    for (const fs::path& volume : volumes)
        std::printf("Pack saved: %s\n", volume.string().c_str());
    std::printf("Files total/skipped/stored/compressed/aliased: %u/%u/%u/%u/%u, folders %u\n", stats.files,
                stats.skipped, stats.stored, stats.compressed, stats.aliased, stats.folders);
    std::printf("Overall: %lluK -> %lluK (%.1f%%), %.1f s\n", static_cast<unsigned long long>(stats.bytes_in / 1024),
                static_cast<unsigned long long>(stats.bytes_out / 1024),
                stats.bytes_in ? 100.0 * static_cast<double>(stats.bytes_out) / static_cast<double>(stats.bytes_in)
                               : 0.0,
                seconds);
    if (!ok)
    {
        std::fprintf(stderr, "ERROR: %s\n", error.c_str());
        return 1;
    }
    return 0;
}
} // namespace xray::devtools::compress
