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

bool IsWordCharacter(xr_wide_char wc) noexcept
{
    if (IsAlphaCharacter(wc))
        return true;
    if (wc >= 0x00C0 && wc <= 0x02AF && wc != 0x00D7 && wc != 0x00F7)
        return true;
    if (wc >= 0x0400 && wc <= 0x04FF)
        return true;
    return false;
}

u8 UnicodeToCp1251Fallback(u16 cp) noexcept
{
    u8 byte = '?';
    if (UnicodeToCp1251Byte(cp, byte))
        return byte;
    return '?';
}

namespace
{
inline char32_t Cp1251ByteToUnicodeOrQuestion(u8 byte) noexcept
{
    const char32_t cp = Cp1251ToUnicode(byte);
    return cp == kReplacementChar ? '?' : cp;
}

bool IsAllowedPrintableUtf8Codepoint(char32_t cp, std::size_t byte_len) noexcept
{
    if (cp == kReplacementChar)
        return false;
    if (byte_len == 2)
    {
        // Reject C1 controls (U+0080..U+009F) and 2-byte CP1251 [А-Я][ё»«—] collisions
        // (e.g. "Пё" 0xCF 0xB8 = U+03F8, "Сё" 0xD1 0xB8 = U+0478, "Я»" 0xDF 0xBB = U+07FB,
        // "Я—" 0xDF 0x97 = U+07D7).
        return (cp >= 0x00A0 && cp <= 0x02AF) || (cp >= 0x0370 && cp <= 0x03CF) || (cp >= 0x0400 && cp <= 0x045F) ||
               cp == 0x0490 || cp == 0x0491;
    }
    return true;
}

bool DecodePrintableUtf8Run(const u8* begin, const u8* end, std::size_t& out_cp_count, bool& out_has_ge_0100) noexcept
{
    out_cp_count = 0;
    out_has_ge_0100 = false;
    const u8* it = begin;
    while (it != end)
    {
        const u8* step_start = it;
        char32_t cp = 0;
        if (!DecodeStrictUTF8Step(it, end, cp))
            return false;
        const std::size_t byte_len = static_cast<std::size_t>(it - step_start);
        if (!IsAllowedPrintableUtf8Codepoint(cp, byte_len))
            return false;
        ++out_cp_count;
        if (cp >= 0x0100)
            out_has_ge_0100 = true;
    }
    return true;
}

enum class TextEncodingMode
{
    PureAscii,
    WholeUtf8,
    MixedUtf8AndCp1251,
    PureCp1251,
};

TextEncodingMode AnalyzeTextEncoding(const u8* begin, const u8* end) noexcept
{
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
        return TextEncodingMode::PureAscii;

    std::size_t total_cp = 0;
    bool total_ge_0100 = false;
    if (DecodePrintableUtf8Run(begin, end, total_cp, total_ge_0100))
        return TextEncodingMode::WholeUtf8;

    const u8* p = begin;
    while (p != end)
    {
        if (*p < 0x80)
        {
            ++p;
            continue;
        }
        const u8* run_start = p;
        while (p != end && *p >= 0x80)
            ++p;

        std::size_t run_cp = 0;
        bool run_ge_0100 = false;
        if (DecodePrintableUtf8Run(run_start, p, run_cp, run_ge_0100) && run_cp >= 2 && run_ge_0100)
            return TextEncodingMode::MixedUtf8AndCp1251;
    }

    return TextEncodingMode::PureCp1251;
}
} // namespace

xr_string NormalizeToUtf8(std::string_view in)
{
    if (in.empty())
        return {};

    const auto* begin = reinterpret_cast<const u8*>(in.data());
    const auto* end = begin + in.size();
    const TextEncodingMode mode = AnalyzeTextEncoding(begin, end);

    if (mode == TextEncodingMode::PureAscii || mode == TextEncodingMode::WholeUtf8)
        return xr_string(in.data(), in.size());

    xr_string out;
    out.reserve(in.size() * 2);

    if (mode == TextEncodingMode::PureCp1251)
    {
        for (const u8* p = begin; p != end; ++p)
        {
            if (*p < 0x80)
                out.push_back(static_cast<char>(*p));
            else
                EncodeUTF8(Cp1251ByteToUnicodeOrQuestion(*p), out);
        }
        return out;
    }

    const u8* p = begin;
    while (p != end)
    {
        if (*p < 0x80)
        {
            out.push_back(static_cast<char>(*p++));
            continue;
        }
        const u8* run_start = p;
        while (p != end && *p >= 0x80)
            ++p;

        std::size_t run_cp = 0;
        bool run_ge_0100 = false;
        if (DecodePrintableUtf8Run(run_start, p, run_cp, run_ge_0100))
        {
            out.append(reinterpret_cast<const char*>(run_start), static_cast<std::size_t>(p - run_start));
        }
        else
        {
            for (const u8* q = run_start; q != p; ++q)
                EncodeUTF8(Cp1251ByteToUnicodeOrQuestion(*q), out);
        }
    }

    return out;
}

u16 DecodeUtf8OrCp1251ToWide(xr_wide_char* WideStr, xr_wide_char* WidePos, u16 WideStrSize, const char* MultiStr)
{
    if (!MultiStr || !MultiStr[0])
        return 0;

    const bool write_any = (WideStr != nullptr) || (WidePos != nullptr);
    if (write_any && WideStrSize < 2)
        return 0;

    const std::size_t len = std::strlen(MultiStr);
    const auto* begin = reinterpret_cast<const u8*>(MultiStr);
    const auto* end = begin + len;
    const TextEncodingMode mode = AnalyzeTextEncoding(begin, end);

    const std::size_t max_chars = write_any ? static_cast<std::size_t>(WideStrSize - 2) : 0xFFFF;
    std::size_t dpos = 0;
    std::size_t consumed_bytes = 0;

    auto emit = [&](char32_t cp, std::size_t byte_offset, std::size_t next_offset) -> bool
    {
        if (dpos >= max_chars)
            return false;
        if (WidePos)
            WidePos[dpos] = static_cast<xr_wide_char>(byte_offset);
        ++dpos;
        if (WideStr)
            WideStr[dpos] = cp > 0xFFFF ? static_cast<xr_wide_char>(kReplacementChar) : static_cast<xr_wide_char>(cp);
        consumed_bytes = next_offset;
        return true;
    };

    if (mode == TextEncodingMode::PureAscii)
    {
        for (std::size_t i = 0; i < len; ++i)
        {
            if (!emit(begin[i], i, i + 1))
                break;
        }
    }
    else if (mode == TextEncodingMode::WholeUtf8)
    {
        const u8* it = begin;
        while (it != end)
        {
            const std::size_t offset = static_cast<std::size_t>(it - begin);
            char32_t cp = 0;
            DecodeStrictUTF8Step(it, end, cp);
            const std::size_t next_offset = static_cast<std::size_t>(it - begin);
            if (!emit(cp, offset, next_offset))
                break;
        }
    }
    else if (mode == TextEncodingMode::PureCp1251)
    {
        for (std::size_t i = 0; i < len; ++i)
        {
            if (!emit(Cp1251ByteToUnicodeOrQuestion(begin[i]), i, i + 1))
                break;
        }
    }
    else
    {
        const u8* p = begin;
        bool stop = false;
        while (p != end && !stop)
        {
            if (*p < 0x80)
            {
                const std::size_t offset = static_cast<std::size_t>(p - begin);
                if (!emit(*p, offset, offset + 1))
                    break;
                ++p;
                continue;
            }
            const u8* run_start = p;
            while (p != end && *p >= 0x80)
                ++p;

            std::size_t run_cp = 0;
            bool run_ge_0100 = false;
            if (DecodePrintableUtf8Run(run_start, p, run_cp, run_ge_0100))
            {
                const u8* it = run_start;
                while (it != p)
                {
                    const std::size_t offset = static_cast<std::size_t>(it - begin);
                    char32_t cp = 0;
                    DecodeStrictUTF8Step(it, p, cp);
                    const std::size_t next_offset = static_cast<std::size_t>(it - begin);
                    if (!emit(cp, offset, next_offset))
                    {
                        stop = true;
                        break;
                    }
                }
            }
            else
            {
                for (const u8* q = run_start; q != p; ++q)
                {
                    const std::size_t offset = static_cast<std::size_t>(q - begin);
                    if (!emit(Cp1251ByteToUnicodeOrQuestion(*q), offset, offset + 1))
                    {
                        stop = true;
                        break;
                    }
                }
            }
        }
    }

    if (WidePos)
        WidePos[dpos] = static_cast<xr_wide_char>(consumed_bytes);
    if (WideStr)
    {
        WideStr[dpos + 1] = 0x0000;
        WideStr[0] = static_cast<xr_wide_char>(dpos);
    }

    return static_cast<u16>(dpos);
}
