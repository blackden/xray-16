////////////////////////////////////////////////////////////////////////////
// Module : os_clipboard.cpp
// Created : 21.02.2008
// Author : Evgeniy Sokolov
// Description : os clipboard class implementation
//
// Modified : 24.07.2018
// Modified by : Xottab_DUTY
////////////////////////////////////////////////////////////////////////////

#include "stdafx.h"

#include "core/os_clipboard.h"
#include "core/Text/StringConversion.hpp"

#include "core/PlatformHooks.h"

// Clipboard goes through `core::PlatformHooks` (filled by L1 `platform`, M2.4 #26).
// Headless (no hooks): copy only logs the text, paste/update see an empty clipboard.
// The clipboard is UTF-8, game text is CP1251: convert with Cp1251Locale(), not the user's
// locale (UTF-8 on macOS / Linux, where Cyrillic became '?' or blanks, #27).

void os_clipboard::copy_to_clipboard(pcstr buf, bool alreadyUTF8 /*= false*/)
{
    const auto set_text = core::GetPlatformHooks().set_clipboard_text;
    bool result = false;
    if (set_text)
    {
        if (alreadyUTF8)
        {
            result = set_text(buf);
        }
        else
        {
            xr_string string = StringToUTF8(buf, Cp1251Locale());
            result = set_text(string.c_str());
        }
    }
    if (!result)
    {
        Msg("! Failed to copy text to the clipboard: %s", set_text ? core::PlatformLastError() : "no platform");
        Log(buf);
    }
}

void os_clipboard::paste_from_clipboard(pstr buffer, size_t buffer_size)
{
    VERIFY(buffer);
    VERIFY(buffer_size > 0);

    const auto get_text = core::GetPlatformHooks().get_clipboard_text;
    xr_string clipData;
    if (!get_text || !get_text(clipData))
        return;

    const xr_string string = StringFromUTF8(clipData.c_str(), Cp1251Locale());

    strncpy_s(buffer, buffer_size, string.c_str(), buffer_size - 1);

    // Control characters (tabs, line breaks) become spaces. CP1251 bytes >= 0x80 are text:
    // the old `std::isprint(c, locale(""))` blanked all Cyrillic under a UTF-8 locale.
    const size_t length = xr_strlen(buffer);
    for (size_t i = 0; i < length; ++i)
    {
        const auto c = static_cast<u8>(buffer[i]);
        if (c < 0x20 || c == 0x7F)
            buffer[i] = ' ';
    }
}

void os_clipboard::update_clipboard(pcstr string)
{
    if (!string)
    {
        Log("! Why are you trying to copy nullptr to the clipboard?!");
        return;
    }

    const auto get_text = core::GetPlatformHooks().get_clipboard_text;
    xr_string clipData;
    if (!get_text || !get_text(clipData))
    {
        copy_to_clipboard(string);
        return;
    }

    const xr_string stringInUTF8 = StringToUTF8(string, Cp1251Locale());

    // clipboard (already UTF-8) + the new string
    clipData += stringInUTF8;
    copy_to_clipboard(clipData.c_str(), true);
}
