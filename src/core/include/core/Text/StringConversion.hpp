#pragma once
#include "core/xrCore.h"

#include <string_view>

typedef u16 xr_wide_char; // Don't replace it with wchar_t, it won't work correctly, I don't know why.

#define MAX_MB_CHARS 4096

u16 mbhMulti2Wide(xr_wide_char* WideStr, xr_wide_char* WidePos, u16 WideStrSize, const char* MultiStr);

// Decodes UTF-8 or legacy CP1251 (including mixed CP1251+UTF-8 concatenations) to BMP code points.
// WideStr[0] = codepoint count (dpos), WideStr[1..dpos] = codepoints (non-BMP -> U+FFFD),
// WideStr[dpos + 1] = 0. WidePos[i] is the 0-based byte offset in MultiStr where char i begins,
// with WidePos[dpos] = bytes consumed (total byte length when not clamped).
// Count-only when both WideStr and WidePos are nullptr. Safely returns 0 if WideStrSize < 2.
u16 DecodeUtf8OrCp1251ToWide(xr_wide_char* WideStr, xr_wide_char* WidePos, u16 WideStrSize, const char* MultiStr);

inline bool Utf8IsContinuation(u8 b) noexcept
{
    return (b & 0xC0) == 0x80;
}

inline size_t Utf8LeadSize(u8 b) noexcept
{
    if (b < 0x80)
        return 1;
    if ((b & 0xE0) == 0xC0)
        return 2;
    if ((b & 0xF0) == 0xE0)
        return 3;
    if ((b & 0xF8) == 0xF0)
        return 4;
    return 1;
}

inline size_t Utf8PrevBoundary(const char* str, size_t pos) noexcept
{
    if (!str || pos == 0)
        return 0;
    --pos;
    while (pos > 0 && Utf8IsContinuation(static_cast<u8>(str[pos])))
        --pos;
    return pos;
}

inline size_t Utf8NextBoundary(const char* str, size_t pos, size_t len) noexcept
{
    if (!str || pos >= len)
        return len;
    const size_t step = Utf8LeadSize(static_cast<u8>(str[pos]));
    if (step > len - pos)
        return len;
    return pos + step;
}

inline size_t Utf8SnapBoundary(const char* str, size_t pos, size_t len) noexcept
{
    if (pos > len)
        pos = len;
    if (!str)
        return pos;
    while (pos > 0 && pos < len && Utf8IsContinuation(static_cast<u8>(str[pos])))
        --pos;
    return pos;
}

IC bool IsNeedSpaceCharacter(xr_wide_char wc)
{
    return ((wc == 0x0020) || (wc == 0x3000) || (wc == 0xFF01) || (wc == 0xFF0C) ||
            // ( wc == 0xFF0D ) ||
            (wc == 0xFF0E) || (wc == 0xFF1A) || (wc == 0xFF1B) || (wc == 0xFF1F) || (wc == 0x2026) || (wc == 0x3002) ||
            (wc == 0x3001));
}

IC bool IsBadStartCharacter(xr_wide_char wc)
{
    return (IsNeedSpaceCharacter(wc) || (wc == 0x0021) || (wc == 0x002C) ||
            // ( wc == 0x002D ) ||
            (wc == 0x002E) || (wc == 0x003A) || (wc == 0x003B) || (wc == 0x003F) || (wc == 0x0029) || (wc == 0xFF09));
}

IC bool IsBadEndCharacter(xr_wide_char wc)
{
    return ((wc == 0x0028) || (wc == 0xFF08) || (wc == 0x4E00));
}
IC bool IsAlphaCharacter(xr_wide_char wc)
{
    return (((wc >= 0x0030) && (wc <= 0x0039)) || ((wc >= 0x0041) && (wc <= 0x005A)) ||
            ((wc >= 0x0061) && (wc <= 0x007A)) || ((wc >= 0xFF10) && (wc <= 0xFF19)) ||
            ((wc >= 0xFF21) && (wc <= 0xFF3A)) || ((wc >= 0xFF41) && (wc <= 0xFF5A)));
}

bool IsWordCharacter(xr_wide_char wc) noexcept;

xr_string StringFromUTF8(const char* string, const std::locale& locale);
xr_string StringToUTF8(const char* string, const std::locale& locale);

// The game's narrow encoding (Windows-1251) as a locale for StringFromUTF8 / StringToUTF8,
// independent of the user's locale: `std::locale("")` is UTF-8 on macOS / Linux and turned
// Cyrillic into '?' / mojibake. Characters CP1251 lacks narrow to the default char.
const std::locale& Cp1251Locale();

// Maps a Unicode BMP code point to its CP1251 byte (0..255), or '?' if unmapped.
// Intended only for legacy 256-slot non-multibyte .dds mod font fallback.
u8 UnicodeToCp1251Fallback(u16 cp) noexcept;

// Normalizes ASCII, printable UTF-8, legacy CP1251, or mixed CP1251+UTF-8 text into valid UTF-8.
xr_string NormalizeToUtf8(std::string_view in);
inline xr_string NormalizeToUtf8(const char* in)
{
    return in ? NormalizeToUtf8(std::string_view(in)) : xr_string{};
}

// Converts valid UTF-8 strings containing Cyrillic (from pre-fix legacy savegames) to CP1251;
// leaves pure ASCII, already-CP1251 strings, and non-lossless/non-Cyrillic inputs untouched.
xr_string NormalizeLegacyUtf8ToCp1251(const char* in);
