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

#include <cstring>

// Clipboard goes through `core::PlatformHooks` (filled by L1 `platform`, M2.4 #26).
// Headless (no hooks): copy only logs the text, paste/update see an empty clipboard.
// Clipboard text is normalized to UTF-8 at the boundary via NormalizeToUtf8().

void os_clipboard::copy_to_clipboard(pcstr buf, bool alreadyUTF8 /*= false*/)
{
    const auto set_text = core::GetPlatformHooks().set_clipboard_text;
    bool result = false;
    if (set_text)
    {
        const xr_string string = alreadyUTF8 ? (buf ? xr_string(buf) : xr_string{}) : NormalizeToUtf8(buf);
        result = set_text(string.c_str());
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

    const xr_string utf8 = NormalizeToUtf8(clipData);
    const size_t copy_len =
        utf8.size() <= buffer_size - 1 ? utf8.size() : Utf8SnapBoundary(utf8.c_str(), buffer_size - 1, utf8.size());
    std::memcpy(buffer, utf8.data(), copy_len);
    buffer[copy_len] = '\0';

    // Control characters (tabs, line breaks) become spaces. UTF-8 multi-byte bytes (>= 0x80) are preserved.
    for (size_t i = 0; i < copy_len; ++i)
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

    const xr_string stringInUTF8 = NormalizeToUtf8(string);

    // clipboard (already UTF-8) + the new string
    clipData += stringInUTF8;
    copy_to_clipboard(clipData.c_str(), true);
}
