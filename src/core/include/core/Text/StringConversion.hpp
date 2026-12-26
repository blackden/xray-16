#pragma once
#include "core/xrCore.h"

typedef u16 xr_wide_char; // Don't replace it with wchar_t, it won't work correctly, I don't know why.

#define MAX_MB_CHARS 4096

u16 mbhMulti2Wide(xr_wide_char* WideStr, xr_wide_char* WidePos, u16 WideStrSize, const char* MultiStr);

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

xr_string StringFromUTF8(const char* string, const std::locale& locale);
xr_string StringToUTF8(const char* string, const std::locale& locale);

// The game's narrow encoding (Windows-1251) as a locale for StringFromUTF8 / StringToUTF8,
// independent of the user's locale: `std::locale("")` is UTF-8 on macOS / Linux and turned
// Cyrillic into '?' / mojibake. Characters CP1251 lacks narrow to the default char.
const std::locale& Cp1251Locale();

// Converts valid UTF-8 strings containing Cyrillic (from pre-fix legacy savegames) to CP1251;
// leaves pure ASCII, already-CP1251 strings, and non-lossless/non-Cyrillic inputs untouched.
xr_string NormalizeLegacyUtf8ToCp1251(const char* in);
