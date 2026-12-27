#include "stdafx.h"
#pragma hdrstop

#include "vfs/PathEncoding.hpp"

#include <algorithm>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace xray::vfs
{
namespace
{
// Unicode code points of CP1251 bytes 0x80..0xBF (0xC0..0xFF map to U+0410..U+044F; 0x98 is unassigned).
constexpr char32_t kCp1251High[64] = {
    0x0402, 0x0403, 0x201A, 0x0453, 0x201E, 0x2026, 0x2020, 0x2021, // 80
    0x20AC, 0x2030, 0x0409, 0x2039, 0x040A, 0x040C, 0x040B, 0x040F, // 88
    0x0452, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, // 90
    0xFFFD, 0x2122, 0x0459, 0x203A, 0x045A, 0x045C, 0x045B, 0x045F, // 98
    0x00A0, 0x040E, 0x045E, 0x0408, 0x00A4, 0x0490, 0x00A6, 0x00A7, // A0
    0x0401, 0x00A9, 0x0404, 0x00AB, 0x00AC, 0x00AD, 0x00AE, 0x0407, // A8
    0x00B0, 0x00B1, 0x0406, 0x0456, 0x0491, 0x00B5, 0x00B6, 0x00B7, // B0
    0x0451, 0x2116, 0x0454, 0x00BB, 0x0458, 0x0405, 0x0455, 0x0457, // B8
};

constexpr char32_t kReplacementChar = 0xFFFD;

constexpr char32_t Cp1251ByteToUnicode(u8 byte) noexcept
{
    if (byte < 0x80)
        return byte;
    if (byte >= 0xC0)
        return 0x0410u + (byte - 0xC0u);
    return kCp1251High[byte - 0x80u];
}

// Returns -1 when `cp` has no representation in CP1251.
int UnicodeToCp1251Byte(char32_t cp) noexcept
{
    if (cp < 0x80)
        return static_cast<int>(cp);
    if (cp >= 0x0410 && cp <= 0x044F)
        return static_cast<int>(0xC0 + (cp - 0x0410));
    if (cp == kReplacementChar)
        return -1;
    for (u8 i = 0; i < 64; ++i)
    {
        if (kCp1251High[i] == cp)
            return static_cast<int>(0x80 + i);
    }
    return -1;
}

void AppendUtf8(char32_t cp, xr_string& out)
{
    if (cp < 0x80)
    {
        out.push_back(static_cast<char>(cp));
    }
    else if (cp < 0x800)
    {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
    else if (cp < 0x10000)
    {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
    else
    {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

// Strict UTF-8 decoder: rejects overlong sequences, UTF-16 surrogates, > U+10FFFF,
// lone continuation bytes, and truncated sequences.
bool DecodeUtf8Strict(std::string_view input, size_t& pos, char32_t& out_cp) noexcept
{
    if (pos >= input.size())
        return false;
    const u8 b0 = static_cast<u8>(input[pos]);
    if (b0 < 0x80)
    {
        out_cp = b0;
        ++pos;
        return true;
    }
    if (b0 >= 0xC2 && b0 <= 0xDF)
    {
        if (pos + 1 >= input.size())
            return false;
        const u8 b1 = static_cast<u8>(input[pos + 1]);
        if ((b1 & 0xC0) != 0x80)
            return false;
        out_cp = ((b0 & 0x1Fu) << 6) | (b1 & 0x3Fu);
        pos += 2;
        return true;
    }
    if (b0 >= 0xE0 && b0 <= 0xEF)
    {
        if (pos + 2 >= input.size())
            return false;
        const u8 b1 = static_cast<u8>(input[pos + 1]);
        const u8 b2 = static_cast<u8>(input[pos + 2]);
        if ((b1 & 0xC0) != 0x80 || (b2 & 0xC0) != 0x80)
            return false;
        if (b0 == 0xE0 && b1 < 0xA0)
            return false; // overlong
        if (b0 == 0xED && b1 > 0x9F)
            return false; // UTF-16 surrogate U+D800..U+DFFF
        out_cp = ((b0 & 0x0Fu) << 12) | ((b1 & 0x3Fu) << 6) | (b2 & 0x3Fu);
        pos += 3;
        return true;
    }
    if (b0 >= 0xF0 && b0 <= 0xF4)
    {
        if (pos + 3 >= input.size())
            return false;
        const u8 b1 = static_cast<u8>(input[pos + 1]);
        const u8 b2 = static_cast<u8>(input[pos + 2]);
        const u8 b3 = static_cast<u8>(input[pos + 3]);
        if ((b1 & 0xC0) != 0x80 || (b2 & 0xC0) != 0x80 || (b3 & 0xC0) != 0x80)
            return false;
        if (b0 == 0xF0 && b1 < 0x90)
            return false; // overlong
        if (b0 == 0xF4 && b1 > 0x8F)
            return false; // > U+10FFFF
        out_cp = ((b0 & 0x07u) << 18) | ((b1 & 0x3Fu) << 12) | ((b2 & 0x3Fu) << 6) | (b3 & 0x3Fu);
        pos += 4;
        return true;
    }
    return false;
}

// Folds macOS HFS+/APFS Cyrillic NFD base + combining mark pairs back into NFC code points.
char32_t TryFoldCyrillicNfd(char32_t base, char32_t mark) noexcept
{
    if (mark == 0x0306) // COMBINING BREVE
    {
        switch (base)
        {
        case 0x0418:
            return 0x0419; // Й
        case 0x0438:
            return 0x0439; // й
        case 0x0423:
            return 0x040E; // Ў
        case 0x0443:
            return 0x045E; // ў
        default:
            return 0;
        }
    }
    if (mark == 0x0308) // COMBINING DIAERESIS
    {
        switch (base)
        {
        case 0x0415:
            return 0x0401; // Ё
        case 0x0435:
            return 0x0451; // ё
        case 0x0406:
            return 0x0407; // Ї
        case 0x0456:
            return 0x0457; // ї
        default:
            return 0;
        }
    }
    if (mark == 0x0301) // COMBINING ACUTE ACCENT
    {
        switch (base)
        {
        case 0x0413:
            return 0x0403; // Ѓ
        case 0x0433:
            return 0x0453; // ѓ
        case 0x041A:
            return 0x040C; // Ќ
        case 0x043A:
            return 0x045C; // ќ
        default:
            return 0;
        }
    }
    return 0;
}

bool TryDecomposeCyrillicNfd(char32_t cp, char32_t& out_base, char32_t& out_mark) noexcept
{
    switch (cp)
    {
    case 0x0419:
        out_base = 0x0418;
        out_mark = 0x0306;
        return true; // Й
    case 0x0439:
        out_base = 0x0438;
        out_mark = 0x0306;
        return true; // й
    case 0x0401:
        out_base = 0x0415;
        out_mark = 0x0308;
        return true; // Ё
    case 0x0451:
        out_base = 0x0435;
        out_mark = 0x0308;
        return true; // ё
    case 0x0407:
        out_base = 0x0406;
        out_mark = 0x0308;
        return true; // Ї
    case 0x0457:
        out_base = 0x0456;
        out_mark = 0x0308;
        return true; // ї
    case 0x0403:
        out_base = 0x0413;
        out_mark = 0x0301;
        return true; // Ѓ
    case 0x0453:
        out_base = 0x0433;
        out_mark = 0x0301;
        return true; // ѓ
    case 0x040C:
        out_base = 0x041A;
        out_mark = 0x0301;
        return true; // Ќ
    case 0x045C:
        out_base = 0x043A;
        out_mark = 0x0301;
        return true; // ќ
    case 0x040E:
        out_base = 0x0423;
        out_mark = 0x0306;
        return true; // Ў
    case 0x045E:
        out_base = 0x0443;
        out_mark = 0x0306;
        return true; // ў
    default:
        return false;
    }
}

bool AllAscii(std::string_view s) noexcept
{
    for (unsigned char c : s)
    {
        if (c >= 0x80)
            return false;
    }
    return true;
}

std::string NormalizePosixPrefix(std::string_view prefix)
{
    std::string out(prefix);
    std::replace(out.begin(), out.end(), '\\', '/');
    while (out.size() > 1 && out.back() == '/')
        out.pop_back();
    return out;
}

struct OsPrefixEntry
{
    std::string vfs_norm;
    std::string os_norm;
};

struct OsPrefixRegistry
{
    std::mutex mutex;
    std::vector<OsPrefixEntry> entries;
};

OsPrefixRegistry& GetPrefixRegistry()
{
    static OsPrefixRegistry registry;
    return registry;
}

bool MatchOsPrefix(std::string_view norm_vfs_path, std::string& out_os_prefix, std::string_view& out_remainder)
{
    auto& reg = GetPrefixRegistry();
    std::lock_guard<std::mutex> lock(reg.mutex);
    if (reg.entries.empty())
        return false;

    const OsPrefixEntry* best = nullptr;
    for (const auto& entry : reg.entries)
    {
        const size_t len = entry.vfs_norm.size();
        if (norm_vfs_path.size() < len)
            continue;
        if (norm_vfs_path.compare(0, len, entry.vfs_norm) != 0)
            continue;
        if (norm_vfs_path.size() > len && norm_vfs_path[len] != '/')
            continue;
        if (!best || len > best->vfs_norm.size())
            best = &entry;
    }
    if (!best)
        return false;

    out_os_prefix = best->os_norm;
    out_remainder = norm_vfs_path.substr(best->vfs_norm.size());
    return true;
}

void AppendCp1251AsUtf8(std::string_view cp1251, bool nfd, xr_string& out)
{
    for (unsigned char byte : cp1251)
    {
        if (byte < 0x80)
        {
            out.push_back(static_cast<char>(byte));
            continue;
        }
        const char32_t cp = Cp1251ByteToUnicode(byte);
        char32_t base = 0;
        char32_t mark = 0;
        if (nfd && TryDecomposeCyrillicNfd(cp, base, mark))
        {
            AppendUtf8(base, out);
            AppendUtf8(mark, out);
        }
        else
        {
            AppendUtf8(cp, out);
        }
    }
}

xr_string ConvertVfsToPosix(pcstr vfsPath, bool nfd)
{
    if (!vfsPath || !vfsPath[0])
        return {};

    const std::string_view input(vfsPath);

    std::string norm_input(input);
    std::replace(norm_input.begin(), norm_input.end(), '\\', '/');

    std::string os_prefix;
    std::string_view remainder;
    if (MatchOsPrefix(norm_input, os_prefix, remainder))
    {
        xr_string out;
        out.reserve(os_prefix.size() + remainder.size() * 3);
        out.append(os_prefix.data(), os_prefix.size());
        AppendCp1251AsUtf8(remainder, nfd, out);
        return out;
    }

    if (AllAscii(norm_input))
        return xr_string(norm_input.data(), norm_input.size());

    xr_string out;
    out.reserve(norm_input.size() * 2);
    AppendCp1251AsUtf8(norm_input, nfd, out);
    return out;
}

void ConvertComponentToCp1251(std::string_view component, xr_string& out)
{
    if (component.empty())
        return;

    if (AllAscii(component))
    {
        out.append(component.data(), component.size());
        return;
    }

    std::vector<char32_t> codepoints;
    codepoints.reserve(component.size());

    size_t pos = 0;
    while (pos < component.size())
    {
        char32_t cp = 0;
        if (!DecodeUtf8Strict(component, pos, cp))
        {
            // Invalid UTF-8 (e.g. legacy Linux raw-CP1251 save): preserve raw bytes unchanged.
            out.append(component.data(), component.size());
            return;
        }
        if (!codepoints.empty())
        {
            const char32_t folded = TryFoldCyrillicNfd(codepoints.back(), cp);
            if (folded != 0)
            {
                codepoints.back() = folded;
                continue;
            }
        }
        codepoints.push_back(cp);
    }

    xr_string converted;
    converted.reserve(codepoints.size());
    for (char32_t cp : codepoints)
    {
        const int cp1251_byte = UnicodeToCp1251Byte(cp);
        if (cp1251_byte < 0)
        {
            // Non-CP1251 character (e.g. CJK OS directory or legacy raw CP1251 colliding
            // with UTF-8 like 0xCF 0xB8 -> U+03F8): preserve component's raw bytes verbatim.
            out.append(component.data(), component.size());
            return;
        }
        converted.push_back(static_cast<char>(cp1251_byte));
    }

    out.append(converted.data(), converted.size());
}
} // namespace

void RegisterOsRootPrefix(std::string_view vfsPrefix, std::string_view osUtf8Prefix)
{
    std::string vfs_norm = NormalizePosixPrefix(vfsPrefix);
    std::string os_norm = NormalizePosixPrefix(osUtf8Prefix);
    if (vfs_norm.empty() || vfs_norm == "/" || os_norm.empty())
        return;

    auto& reg = GetPrefixRegistry();
    std::lock_guard<std::mutex> lock(reg.mutex);
    for (auto& entry : reg.entries)
    {
        if (entry.vfs_norm == vfs_norm)
        {
            entry.os_norm = std::move(os_norm);
            return;
        }
    }
    reg.entries.push_back(OsPrefixEntry{std::move(vfs_norm), std::move(os_norm)});
}

void ClearOsRootPrefixes()
{
    auto& reg = GetPrefixRegistry();
    std::lock_guard<std::mutex> lock(reg.mutex);
    reg.entries.clear();
}

xr_string Cp1251ToUtf8(std::string_view cp1251)
{
    if (cp1251.empty())
        return {};
    if (AllAscii(cp1251))
        return xr_string(cp1251.data(), cp1251.size());

    xr_string out;
    out.reserve(cp1251.size() * 2);
    AppendCp1251AsUtf8(cp1251, false, out);
    return out;
}

xr_string ToPosixPath(pcstr vfsPath)
{
    return ConvertVfsToPosix(vfsPath, false);
}

xr_string ToPosixNfdPath(pcstr vfsPath)
{
    return ConvertVfsToPosix(vfsPath, true);
}

xr_string Utf8ToCp1251Path(std::string_view osUtf8)
{
    if (osUtf8.empty())
        return {};

    if (AllAscii(osUtf8))
    {
        xr_string out(osUtf8.data(), osUtf8.size());
        std::replace(out.begin(), out.end(), '/', '\\');
        return out;
    }

    xr_string out;
    out.reserve(osUtf8.size());

    size_t start = 0;
    while (start <= osUtf8.size())
    {
        const size_t slash = osUtf8.find_first_of("/\\", start);
        const size_t end = (slash == std::string_view::npos) ? osUtf8.size() : slash;
        ConvertComponentToCp1251(osUtf8.substr(start, end - start), out);
        if (slash == std::string_view::npos)
            break;
        out.push_back('\\');
        start = slash + 1;
    }
    return out;
}

xr_string FromPosixPath(pcstr osPath)
{
    if (!osPath || !osPath[0])
        return {};
    return Utf8ToCp1251Path(std::string_view(osPath));
}
} // namespace xray::vfs
