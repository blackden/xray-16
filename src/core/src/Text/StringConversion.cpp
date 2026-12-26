#include "stdafx.h"

#include "core/Text/StringConversion.hpp"

#include <locale>
#include <string>
#include <type_traits>

#define BITS1_MASK 0x80 // 10000000b
#define BITS2_MASK 0xC0 // 11000000b
#define BITS3_MASK 0xE0 // 11100000b
#define BITS4_MASK 0xF0 // 11110000b

#define BITS1_EXP 0x00 // 00000000b
#define BITS2_EXP 0x80 // 10000000b
#define BITS3_EXP 0xC0 // 11000000b
#define BITS4_EXP 0xE0 // 11100000b

// MB_DUMB_CONVERSION - ignore non UTF-8 compliant sequences, as-is conversion
#define MB_DUMB_CONVERSION

#ifdef MB_DUMB_CONVERSION

u16 mbhMulti2WideDumb(xr_wide_char* WideStr, xr_wide_char* WidePos, u16 WideStrSize, const char* MultiStr)
{
    u16 spos = 0, dpos = 0;
    u8 b1;
    xr_wide_char wc = 0;

    VERIFY(MultiStr);

    if (!MultiStr[0])
        return 0;

    if (WideStr || WidePos)
        VERIFY2(((WideStrSize > 0) && (WideStrSize < 0xFFFF)), make_string("'WideStrSize'=%hu", WideStrSize));

    while ((b1 = MultiStr[spos++]) != 0x00)
    {
        if (WidePos)
            WidePos[dpos] = spos;

        dpos++;

        wc = b1;

        if (WideStr)
        {
            VERIFY2((dpos < WideStrSize), make_string("S1: '%s',%hu<%hu", MultiStr, dpos, WideStrSize));
            WideStr[dpos] = wc;
        }
    }

    if (WidePos)
        WidePos[dpos] = spos;

    if (WideStr)
    {
        VERIFY2((dpos < WideStrSize), make_string("S2: '%s',%hu<%hu", MultiStr, dpos, WideStrSize));
        WideStr[dpos + 1] = 0x0000;
    }

    if (WideStr)
        WideStr[0] = dpos;

    return dpos;
}

#endif // MB_DUMB_CONVERSION

u16 mbhMulti2Wide(xr_wide_char* WideStr, xr_wide_char* WidePos, u16 WideStrSize, const char* MultiStr)
{
    u16 spos = 0;
    u16 dpos = 0;
    u8 b1, b2, b3;
    xr_wide_char wc = 0;

    VERIFY(MultiStr);

    if (!MultiStr[0])
        return 0;

    if (WideStr || WidePos)
        VERIFY2(((WideStrSize > 0) && (WideStrSize < 0xFFFF)), make_string("'WideStrSize'=%hu", WideStrSize));

    while ((b1 = MultiStr[spos]) != 0x00)
    {
        if (WidePos)
            WidePos[dpos] = spos;

        spos++;

        if ((b1 & BITS1_MASK) == BITS1_EXP)
        {
            wc = b1;
        }
        else if ((b1 & BITS3_MASK) == BITS3_EXP)
        {
            b2 = MultiStr[spos++];
#ifdef MB_DUMB_CONVERSION
            if (!(b2 && ((b2 & BITS2_MASK) == BITS2_EXP)))
                return mbhMulti2WideDumb(WideStr, WidePos, WideStrSize, MultiStr);
#else
            VERIFY2((b2 && ((b2 & BITS2_MASK) == BITS2_EXP)),
                    make_string("B2: '%s',@%hu,[%hc][%hc]", MultiStr, spos, b1, b2));
#endif
            wc = ((b1 & ~BITS3_MASK) << 6) | (b2 & ~BITS2_MASK);
        }
        else if ((b1 & BITS4_MASK) == BITS4_EXP)
        {
            b2 = MultiStr[spos++];
#ifdef MB_DUMB_CONVERSION
            if (!(b2 && ((b2 & BITS2_MASK) == BITS2_EXP)))
                return mbhMulti2WideDumb(WideStr, WidePos, WideStrSize, MultiStr);
#else
            VERIFY2((b2 && ((b2 & BITS2_MASK) == BITS2_EXP)),
                    make_string("B31: '%s',@%hu,[%hc][%hc]", MultiStr, spos, b1, b2));
#endif
            b3 = MultiStr[spos++];
#ifdef MB_DUMB_CONVERSION
            if (!(b3 && ((b3 & BITS2_MASK) == BITS2_EXP)))
                return mbhMulti2WideDumb(WideStr, WidePos, WideStrSize, MultiStr);
#else
            VERIFY2((b3 && ((b3 & BITS2_MASK) == BITS2_EXP)),
                    make_string("B32: '%s',@%hu,[%hc][%hc][%hc]", MultiStr, spos, b1, b2, b3));
#endif
            wc = ((b1 & ~BITS4_MASK) << 12) | ((b2 & ~BITS2_MASK) << 6) | (b3 & ~BITS2_MASK);
        }
        else
        {
#ifdef MB_DUMB_CONVERSION
            return mbhMulti2WideDumb(WideStr, WidePos, WideStrSize, MultiStr);
#else
            VERIFY2(0, make_string("B1: '%s',@%hu,[%hc]", MultiStr, spos, b1));
#endif
        }

        dpos++;

        if (WideStr)
        {
            VERIFY2((dpos < WideStrSize), make_string("S1: '%s',%hu<%hu", MultiStr, dpos, WideStrSize));
            WideStr[dpos] = wc;
        }
    }

    if (WidePos)
        WidePos[dpos] = spos;

    if (WideStr)
    {
        VERIFY2((dpos < WideStrSize), make_string("S2: '%s',%hu<%hu", MultiStr, dpos, WideStrSize));
        WideStr[dpos + 1] = 0x0000;
    }

    if (WideStr)
        WideStr[0] = dpos;

    return dpos;
}

namespace
{
constexpr char32_t kReplacementChar = 0xFFFD;
constexpr char32_t kMaxCodePoint = 0x10FFFF;
// Largest code point a single wchar_t can hold: BMP for UTF-16/UCS-2 (Windows), full range for UTF-32.
constexpr char32_t kMaxWideCodePoint = sizeof(wchar_t) >= 4 ? kMaxCodePoint : 0xFFFF;

constexpr bool IsSurrogate(char32_t cp)
{
    return cp >= 0xD800 && cp <= 0xDFFF;
}
constexpr bool IsContinuation(u8 byte)
{
    return (byte & 0xC0) == 0x80;
}

// Decodes one code point starting at `it` and advances `it` past it.
// Strict UTF-8 (RFC 3629): rejects overlong forms, surrogates and values above U+10FFFF.
// On an ill-formed sequence, returns U+FFFD and consumes its maximal valid prefix
// (Unicode "maximal subpart" practice), so one bad byte never swallows the following valid character.
char32_t DecodeUTF8(const u8*& it, const u8* end)
{
    const u8 lead = *it++;
    if (lead < 0x80)
        return lead;

    std::size_t tail;
    char32_t cp;
    u8 lo = 0x80, hi = 0xBF; // allowed range of the second byte, narrowed to exclude overlongs/surrogates/>U+10FFFF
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
            lo = 0xA0;
        else if (lead == 0xED)
            hi = 0x9F;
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
        return kReplacementChar; // stray continuation byte, C0/C1 overlong lead, or F5..FF

    for (std::size_t i = 0; i < tail; ++i)
    {
        if (it == end)
            return kReplacementChar;
        const u8 byte = *it;
        if (i == 0 ? (byte < lo || byte > hi) : !IsContinuation(byte))
            return kReplacementChar;
        cp = (cp << 6) | (byte & 0x3F);
        ++it;
    }
    return cp;
}

void EncodeUTF8(char32_t cp, xr_string& out)
{
    if (cp > kMaxCodePoint || IsSurrogate(cp))
        cp = kReplacementChar;

    if (cp < 0x80)
        out += static_cast<char>(cp);
    else if (cp < 0x800)
    {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
    else if (cp < 0x10000)
    {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
    else
    {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}
} // namespace

xr_string StringFromUTF8(const char* in, const std::locale& locale)
{
    const auto* it = reinterpret_cast<const u8*>(in);
    const auto* end = it + xr_strlen(in);

    std::wstring wstr;
    wstr.reserve(end - it);
    while (it != end)
    {
        char32_t cp = DecodeUTF8(it, end);
        // A code point that does not fit one wchar_t (non-BMP on UTF-16 platforms) becomes U+FFFD;
        // the narrow locale cannot represent it anyway and narrow() maps it to '?'.
        if (cp > kMaxWideCodePoint)
            cp = kReplacementChar;
        wstr += static_cast<wchar_t>(cp);
    }

    xr_string result(wstr.size(), '\0');
    std::use_facet<std::ctype<wchar_t>>(locale).narrow(wstr.data(), wstr.data() + wstr.size(), '?', result.data());
    return result;
}

xr_string StringToUTF8(const char* in, const std::locale& locale)
{
    const std::size_t length = xr_strlen(in);
    std::wstring wstr(length, L'\0');
    std::use_facet<std::ctype<wchar_t>>(locale).widen(in, in + length, wstr.data());

    xr_string result;
    result.reserve(length * 2);
    for (std::size_t i = 0; i < wstr.size(); ++i)
    {
        char32_t cp = static_cast<std::make_unsigned_t<wchar_t>>(wstr[i]);
        if constexpr (sizeof(wchar_t) == 2)
        {
            // UTF-16: join a valid surrogate pair; a lone surrogate is replaced in EncodeUTF8.
            if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < wstr.size())
            {
                const char32_t low = static_cast<std::make_unsigned_t<wchar_t>>(wstr[i + 1]);
                if (low >= 0xDC00 && low <= 0xDFFF)
                {
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                    ++i;
                }
            }
        }
        EncodeUTF8(cp, result);
    }
    return result;
}

namespace
{
// Unicode of CP1251 bytes 0x80..0xBF (0xC0..0xFF are U+0410..U+044F; 0x98 is unassigned).
constexpr char16_t kCp1251High[64] = {
    0x0402, 0x0403, 0x201A, 0x0453, 0x201E, 0x2026, 0x2020, 0x2021, // 80
    0x20AC, 0x2030, 0x0409, 0x2039, 0x040A, 0x040C, 0x040B, 0x040F, // 88
    0x0452, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, // 90
    0xFFFD, 0x2122, 0x0459, 0x203A, 0x045A, 0x045C, 0x045B, 0x045F, // 98
    0x00A0, 0x040E, 0x045E, 0x0408, 0x00A4, 0x0490, 0x00A6, 0x00A7, // A0
    0x0401, 0x00A9, 0x0404, 0x00AB, 0x00AC, 0x00AD, 0x00AE, 0x0407, // A8
    0x00B0, 0x00B1, 0x0406, 0x0456, 0x0491, 0x00B5, 0x00B6, 0x00B7, // B0
    0x0451, 0x2116, 0x0454, 0x00BB, 0x0458, 0x0405, 0x0455, 0x0457, // B8
};

char32_t Cp1251ToUnicode(u8 byte)
{
    if (byte < 0x80)
        return byte;
    if (byte >= 0xC0)
        return 0x0410 + (byte - 0xC0);
    return kCp1251High[byte - 0x80];
}

// ctype<wchar_t> that widens / narrows through the CP1251 table, whatever the C locale is.
class Cp1251Ctype final : public std::ctype<wchar_t>
{
public:
    explicit Cp1251Ctype(std::size_t refs = 0) : std::ctype<wchar_t>(refs) {}

protected:
    wchar_t do_widen(char c) const override { return static_cast<wchar_t>(Cp1251ToUnicode(static_cast<u8>(c))); }
    const char* do_widen(const char* lo, const char* hi, wchar_t* dest) const override
    {
        for (; lo != hi; ++lo, ++dest)
            *dest = do_widen(*lo);
        return hi;
    }
    char do_narrow(wchar_t wc, char dfault) const override
    {
        const char32_t cp = static_cast<std::make_unsigned_t<wchar_t>>(wc);
        if (cp < 0x80)
            return static_cast<char>(cp);
        if (cp >= 0x0410 && cp <= 0x044F)
            return static_cast<char>(0xC0 + (cp - 0x0410));
        if (cp == kReplacementChar)
            return dfault;
        for (u8 i = 0; i < 64; ++i)
        {
            if (static_cast<char32_t>(kCp1251High[i]) == cp)
                return static_cast<char>(0x80 + i);
        }
        return dfault;
    }
    const wchar_t* do_narrow(const wchar_t* lo, const wchar_t* hi, char dfault, char* dest) const override
    {
        for (; lo != hi; ++lo, ++dest)
            *dest = do_narrow(*lo, dfault);
        return hi;
    }
};
} // namespace

const std::locale& Cp1251Locale()
{
    static const std::locale locale(std::locale::classic(), new Cp1251Ctype()); // owns the facet (refs == 0)
    return locale;
}

namespace
{
bool DecodeStrictUTF8Step(const u8*& it, const u8* end, char32_t& out_cp) noexcept
{
    const u8 lead = *it++;
    if (lead < 0x80)
    {
        out_cp = lead;
        return true;
    }

    std::size_t tail = 0;
    char32_t cp = 0;
    u8 lo = 0x80;
    u8 hi = 0xBF;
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
            lo = 0xA0;
        else if (lead == 0xED)
            hi = 0x9F;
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
    {
        return false;
    }

    for (std::size_t i = 0; i < tail; ++i)
    {
        if (it == end)
            return false;
        const u8 byte = *it++;
        if (i == 0 ? (byte < lo || byte > hi) : !IsContinuation(byte))
            return false;
        cp = (cp << 6) | (byte & 0x3F);
    }

    out_cp = cp;
    return true;
}

bool UnicodeToCp1251Byte(char32_t cp, u8& out_byte) noexcept
{
    if (cp < 0x80)
    {
        out_byte = static_cast<u8>(cp);
        return true;
    }
    if (cp >= 0x0410 && cp <= 0x044F)
    {
        out_byte = static_cast<u8>(0xC0 + (cp - 0x0410));
        return true;
    }
    if (cp == kReplacementChar)
        return false;
    for (u8 i = 0; i < 64; ++i)
    {
        if (static_cast<char32_t>(kCp1251High[i]) == cp)
        {
            out_byte = static_cast<u8>(0x80 + i);
            return true;
        }
    }
    return false;
}
} // namespace

xr_string NormalizeLegacyUtf8ToCp1251(const char* in)
{
    if (!in || !*in)
        return {};

    const auto* begin = reinterpret_cast<const u8*>(in);
    const std::size_t len = std::strlen(in);
    const auto* end = begin + len;

    bool has_high = false;
    for (const u8* p = begin; p != end; ++p)
    {
        if (*p >= 0x80)
        {
            has_high = true;
            break;
        }
    }
    if (!has_high)
        return xr_string(in, len);

    xr_string out;
    out.reserve(len);
    bool has_cyrillic = false;

    const u8* it = begin;
    while (it != end)
    {
        char32_t cp = 0;
        if (!DecodeStrictUTF8Step(it, end, cp))
            return xr_string(in, len);

        if (cp >= 0x0400 && cp <= 0x04FF)
            has_cyrillic = true;

        u8 byte = 0;
        if (!UnicodeToCp1251Byte(cp, byte))
            return xr_string(in, len);

        out.push_back(static_cast<char>(byte));
    }

    if (!has_cyrillic)
        return xr_string(in, len);

    return out;
}
