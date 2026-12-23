#include "platform/TextInput.hpp"

#include <cmath>

namespace xray::platform
{
namespace
{
// Unicode of CP1251 bytes 0x80..0xBF (0xC0..0xFF are U+0410..U+044F; 0x98 is unassigned).
constexpr char16_t kCp1251High[64] = {
    0x0402, 0x0403, 0x201A, 0x0453, 0x201E, 0x2026, 0x2020, 0x2021, // 80
    0x20AC, 0x2030, 0x0409, 0x2039, 0x040A, 0x040C, 0x040B, 0x040F, // 88
    0x0452, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, // 90
    0x0000, 0x2122, 0x0459, 0x203A, 0x045A, 0x045C, 0x045B, 0x045F, // 98
    0x00A0, 0x040E, 0x045E, 0x0408, 0x00A4, 0x0490, 0x00A6, 0x00A7, // A0
    0x0401, 0x00A9, 0x0404, 0x00AB, 0x00AC, 0x00AD, 0x00AE, 0x0407, // A8
    0x00B0, 0x00B1, 0x0406, 0x0456, 0x0491, 0x00B5, 0x00B6, 0x00B7, // B0
    0x0451, 0x2116, 0x0454, 0x00BB, 0x0458, 0x0405, 0x0455, 0x0457, // B8
};

// Unicode code point -> CP1251 byte; false when there is none.
bool ToCp1251(char32_t cp, char& out)
{
    if (cp < 0x80)
    {
        out = static_cast<char>(cp);
        return true;
    }
    if (cp >= 0x0410 && cp <= 0x044F)
    {
        out = static_cast<char>(0xC0 + (cp - 0x0410));
        return true;
    }
    for (unsigned i = 0; i < 64; ++i)
    {
        if (kCp1251High[i] != 0 && static_cast<char32_t>(kCp1251High[i]) == cp)
        {
            out = static_cast<char>(0x80 + i);
            return true;
        }
    }
    return false;
}

constexpr bool IsContinuation(unsigned char b)
{
    return (b & 0xC0) == 0x80;
}

// Strict UTF-8 decode of one code point at `i` (advances `i`); false on a malformed
// sequence, after which `i` points at the first byte that did not fit it (one
// fallback per maximal ill-formed subpart, like xrCore's DecodeUTF8).
bool DecodeOne(std::string_view s, std::size_t& i, char32_t& cp)
{
    const auto lead = static_cast<unsigned char>(s[i++]);
    std::size_t tail;
    unsigned char lo = 0x80, hi = 0xBF;
    if (lead < 0x80)
    {
        cp = lead;
        return true;
    }
    if (lead >= 0xC2 && lead <= 0xDF)
    {
        tail = 1;
        cp = lead & 0x1F;
    }
    else if (lead >= 0xE0 && lead <= 0xEF)
    {
        tail = 2;
        cp = lead & 0x0F;
        if (lead == 0xE0)
            lo = 0xA0; // overlong
        else if (lead == 0xED)
            hi = 0x9F; // surrogates
    }
    else if (lead >= 0xF0 && lead <= 0xF4)
    {
        tail = 3;
        cp = lead & 0x07;
        if (lead == 0xF0)
            lo = 0x90;
        else if (lead == 0xF4)
            hi = 0x8F;
    }
    else
        return false;

    for (std::size_t k = 0; k < tail; ++k)
    {
        if (i >= s.size())
            return false;
        const auto b = static_cast<unsigned char>(s[i]);
        if (k == 0 ? (b < lo || b > hi) : !IsContinuation(b))
            return false;
        cp = (cp << 6) | (b & 0x3F);
        ++i;
    }
    return true;
}
} // namespace

ScrollAccumulator::Steps ScrollAccumulator::Push(float dx, float dy) noexcept
{
    const auto axis = [](float& rest, float delta) -> int
    {
        if (!std::isfinite(delta))
            return 0;
        if ((rest > 0.0f && delta < 0.0f) || (rest < 0.0f && delta > 0.0f))
            rest = 0.0f; // direction reversed
        rest += delta;
        const float whole = std::trunc(rest);
        rest -= whole;
        return static_cast<int>(whole);
    };
    Steps steps;
    steps.x = axis(m_rest_x, dx);
    steps.y = axis(m_rest_y, dy);
    return steps;
}

std::string SanitizeTextInput(std::string_view utf8)
{
    std::string out;
    out.reserve(utf8.size());
    for (const char c : utf8)
    {
        const auto b = static_cast<unsigned char>(c);
        if (b < 0x20 || b == 0x7F)
            continue;
        out += c;
    }
    return out;
}

std::string Utf8ToCp1251(std::string_view utf8, char fallback)
{
    std::string out;
    out.reserve(utf8.size());
    std::size_t i = 0;
    while (i < utf8.size())
    {
        char32_t cp = 0;
        char byte = fallback;
        if (DecodeOne(utf8, i, cp) && !ToCp1251(cp, byte))
            byte = fallback;
        out += byte;
    }
    return out;
}
} // namespace xray::platform
