#include "render/shader_compiler/ShaderCompiler.hpp"

#include "vfs/vfs.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace xray::render::shader_compiler
{
namespace
{
std::string_view trim(std::string_view sv) noexcept
{
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n'))
        sv.remove_prefix(1);
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n'))
        sv.remove_suffix(1);
    return sv;
}

std::string normalize_path(std::string_view p)
{
    std::string out;
    out.reserve(p.size());
    bool prev_slash = false;
    for (char ch : p)
    {
        char c = (ch == '\\') ? '/' : ch;
        if (c == '/')
        {
            if (prev_slash)
                continue;
            prev_slash = true;
        }
        else
        {
            prev_slash = false;
        }
        out.push_back(c);
    }
    while (out.size() >= 2 && out[0] == '.' && out[1] == '/')
        out.erase(0, 2);
    return out;
}

bool is_valid_identifier(std::string_view s) noexcept
{
    if (s.empty())
        return false;
    const auto is_start = [](unsigned char c) { return std::isalpha(c) != 0 || c == '_'; };
    const auto is_cont = [](unsigned char c) { return std::isalnum(c) != 0 || c == '_'; };
    if (!is_start(static_cast<unsigned char>(s.front())))
        return false;
    for (size_t i = 1; i < s.size(); ++i)
    {
        if (!is_cont(static_cast<unsigned char>(s[i])))
            return false;
    }
    return true;
}

bool iequals_ascii(std::string_view a, std::string_view b) noexcept
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i)
    {
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
            return false;
    }
    return true;
}

bool ends_with_stage_ext(std::string_view name) noexcept
{
    return name.size() >= 3 && (name.substr(name.size() - 3) == ".vs" || name.substr(name.size() - 3) == ".ps");
}

std::string_view stage_ext(ShaderStage stage) noexcept
{
    return stage == ShaderStage::Vertex ? ".vs" : ".ps";
}
} // namespace

void VariantTable::Clear() noexcept
{
    m_entries.clear();
}

bool VariantTable::LoadFromMemory(std::string_view text, std::string* error)
{
    std::vector<VariantEntry> parsed;
    std::unordered_set<std::string> seen_keys;

    bool in_variants = false;
    size_t line_num = 0;
    size_t pos = 0;

    while (pos <= text.size())
    {
        const size_t nl = text.find('\n', pos);
        const std::string_view raw_line =
            (nl == std::string_view::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
        pos = (nl == std::string_view::npos) ? text.size() + 1 : nl + 1;
        ++line_num;

        const size_t comment_pos = raw_line.find(';');
        const std::string_view no_comment =
            (comment_pos == std::string_view::npos) ? raw_line : raw_line.substr(0, comment_pos);
        const std::string_view line = trim(no_comment);
        if (line.empty())
            continue;

        if (line.front() == '[')
        {
            if (line.back() != ']')
            {
                if (error)
                    *error = "variants.ltx line " + std::to_string(line_num) + ": malformed section header";
                return false;
            }
            const std::string_view sec = trim(line.substr(1, line.size() - 2));
            in_variants = iequals_ascii(sec, "variants");
            continue;
        }

        if (!in_variants)
            continue;

        const size_t eq_pos = line.find('=');
        if (eq_pos == std::string_view::npos)
        {
            if (error)
                *error = "variants.ltx line " + std::to_string(line_num) + ": expected 'logical_name = canonical_file'";
            return false;
        }

        const std::string_view raw_key = trim(line.substr(0, eq_pos));
        const std::string_view rhs = trim(line.substr(eq_pos + 1));
        if (raw_key.empty() || rhs.empty())
        {
            if (error)
                *error = "variants.ltx line " + std::to_string(line_num) + ": empty key or value";
            return false;
        }

        const std::string key = normalize_path(raw_key);
        if (!seen_keys.insert(key).second)
        {
            if (error)
                *error = "variants.ltx line " + std::to_string(line_num) + ": duplicate variant '" + key + "'";
            return false;
        }

        const size_t bar_pos = rhs.find('|');
        const std::string_view raw_file = trim(bar_pos == std::string_view::npos ? rhs : rhs.substr(0, bar_pos));
        if (raw_file.empty())
        {
            if (error)
                *error = "variants.ltx line " + std::to_string(line_num) + ": missing canonical file";
            return false;
        }

        VariantEntry entry;
        entry.logical_name = key;
        entry.canonical_file = normalize_path(raw_file);

        if (bar_pos != std::string_view::npos)
        {
            std::string_view macros = rhs.substr(bar_pos + 1);
            size_t mpos = 0;
            while (mpos <= macros.size())
            {
                const size_t comma = macros.find(',', mpos);
                const std::string_view raw_tok =
                    (comma == std::string_view::npos) ? macros.substr(mpos) : macros.substr(mpos, comma - mpos);
                mpos = (comma == std::string_view::npos) ? macros.size() + 1 : comma + 1;

                const std::string_view tok = trim(raw_tok);
                if (tok.empty())
                    continue;

                MacroDefine def;
                if (tok.front() == '!')
                {
                    def.undef = true;
                    def.name = std::string(trim(tok.substr(1)));
                    if (!is_valid_identifier(def.name))
                    {
                        if (error)
                            *error = "variants.ltx line " + std::to_string(line_num) + ": invalid !UNDEF macro '" +
                                     std::string(tok) + "'";
                        return false;
                    }
                }
                else
                {
                    const size_t meq = tok.find('=');
                    if (meq != std::string_view::npos)
                    {
                        def.name = std::string(trim(tok.substr(0, meq)));
                        def.value = std::string(trim(tok.substr(meq + 1)));
                    }
                    else
                    {
                        def.name = std::string(tok);
                        def.value = "1";
                    }
                    if (!is_valid_identifier(def.name))
                    {
                        if (error)
                            *error = "variants.ltx line " + std::to_string(line_num) + ": invalid macro name '" +
                                     std::string(tok) + "'";
                        return false;
                    }
                }
                entry.defines.push_back(std::move(def));
            }
        }

        parsed.push_back(std::move(entry));
    }

    m_entries = std::move(parsed);
    return true;
}

bool VariantTable::LoadFromFile(const std::filesystem::path& path, std::string* error)
{
#if !defined(_WIN32)
    std::string normalized = path.string();
    std::replace(normalized.begin(), normalized.end(), '\\', '/');
    const std::filesystem::path fs_path(normalized);
#else
    const std::filesystem::path& fs_path = path;
#endif
    std::ifstream file(fs_path, std::ios::binary);
    if (!file)
    {
        if (error)
            *error = "Cannot open variant table file: " + fs_path.string();
        return false;
    }
    std::ostringstream oss;
    oss << file.rdbuf();
    return LoadFromMemory(oss.str(), error);
}

bool VariantTable::LoadFromVfs(std::string_view vfs_path, std::string* error)
{
    if (!xr_FS)
    {
        if (error)
            *error = "VFS is not initialized";
        return false;
    }
    const std::string path_str(vfs_path);
    IReader* reader = FS.r_open(path_str.c_str());
    if (!reader)
    {
        if (error)
            *error = "Cannot open variant table from VFS: " + path_str;
        return false;
    }
    std::string content;
    const size_t len = reader->length();
    content.resize(len);
    if (len > 0)
        reader->r(content.data(), len);
    FS.r_close(reader);
    return LoadFromMemory(content, error);
}

std::optional<VariantEntry> VariantTable::Resolve(std::string_view logical_name, ShaderStage stage) const
{
    const std::string normalized = normalize_path(logical_name);
    if (normalized.empty())
        return std::nullopt;

    const auto find_exact = [&](std::string_view key) -> const VariantEntry*
    {
        for (const auto& e : m_entries)
        {
            if (e.logical_name == key)
                return &e;
        }
        return nullptr;
    };

    const VariantEntry* first = nullptr;
    if (ends_with_stage_ext(normalized))
    {
        first = find_exact(normalized);
    }
    else
    {
        first = find_exact(normalized + std::string(stage_ext(stage)));
        if (!first)
            first = find_exact(normalized);
    }

    if (!first)
        return std::nullopt;

    // Follow chained entries (max depth 8) with cycle protection; outer defines override inner ones.
    std::vector<const VariantEntry*> chain{first};
    std::unordered_set<std::string> visited{first->logical_name};
    const VariantEntry* cur = first;

    for (int depth = 0; depth < 8; ++depth)
    {
        if (cur->canonical_file == cur->logical_name)
            break;

        const VariantEntry* next = nullptr;
        if (ends_with_stage_ext(cur->canonical_file))
        {
            next = find_exact(cur->canonical_file);
        }
        else
        {
            next = find_exact(cur->canonical_file + std::string(stage_ext(stage)));
            if (!next)
                next = find_exact(cur->canonical_file);
        }

        if (!next)
            break;
        if (!visited.insert(next->logical_name).second)
            return std::nullopt; // cycle
        chain.push_back(next);
        cur = next;
    }

    VariantEntry resolved;
    resolved.logical_name = first->logical_name;
    resolved.canonical_file = chain.back()->canonical_file;
    for (auto it = chain.rbegin(); it != chain.rend(); ++it)
    {
        resolved.defines.insert(resolved.defines.end(), (*it)->defines.begin(), (*it)->defines.end());
    }
    return resolved;
}

bool VariantTable::Contains(std::string_view logical_name, ShaderStage stage) const
{
    return Resolve(logical_name, stage).has_value();
}

size_t VariantTable::Size() const noexcept
{
    return m_entries.size();
}

std::vector<std::string> VariantTable::LogicalNames() const
{
    std::vector<std::string> names;
    names.reserve(m_entries.size());
    for (const auto& e : m_entries)
        names.push_back(e.logical_name);
    std::sort(names.begin(), names.end());
    return names;
}

std::string VariantTable::CanonicalDigestInput(std::string_view logical_name, ShaderStage stage) const
{
    const auto resolved = Resolve(logical_name, stage);
    if (!resolved)
        return {};
    std::string out = resolved->canonical_file;
    for (const auto& d : resolved->defines)
    {
        out.push_back('|');
        if (d.undef)
        {
            out.push_back('!');
            out += d.name;
        }
        else
        {
            out += d.name;
            out.push_back('=');
            out += d.value;
        }
    }
    return out;
}
} // namespace xray::render::shader_compiler
