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

#include <locale>

// Clipboard goes through `core::PlatformHooks` (filled by L1 `platform`, M2.4 #26).
// Headless (no hooks): copy only logs the text, paste/update see an empty clipboard.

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
            static std::locale locale("");
            xr_string string = StringToUTF8(buf, locale);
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

    static std::locale locale("");
    const xr_string string = StringFromUTF8(clipData.c_str(), locale);

    strncpy_s(buffer, buffer_size, string.c_str(), buffer_size - 1);

    const size_t length = xr_strlen(buffer);
    for (size_t i = 0; i < length; ++i)
    {
        const char c = buffer[i];
        if ((std::isprint(c, locale) == 0 && c != char(-1)) || c == '\t' || c == '\n') // "я" = -1
        {
            buffer[i] = ' ';
        }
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

    static std::locale locale("");
    const xr_string stringInUTF8 = StringToUTF8(string, locale);

    // clipboard (already UTF-8) + the new string
    clipData += stringInUTF8;
    copy_to_clipboard(clipData.c_str(), true);
}
