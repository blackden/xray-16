#include "stdafx.h"
#include "VfsAccess.h"
#pragma hdrstop

#include <lzokay.hpp>

//==============================================================================

thread_local lzokay::Dict<> rtc9_dict;

static u8* _LZO_Dictionary = nullptr;
static u32 _LZO_DictionarySize = 0;

//------------------------------------------------------------------------------

void rtc9_initialize()
{
    static bool initialized = false;

    if (initialized)
        return;

    string_path file_name;

    core::vfs_access::update_path(file_name, "$game_config$", "mp" DELIMITER "lzo-dict.bin");

    if (core::vfs_access::exist(file_name))
    {
        IReader* reader = core::vfs_access::r_open(file_name);

        R_ASSERT(reader);

        _LZO_DictionarySize = reader->length();
        _LZO_Dictionary = (u8*)xr_malloc(_LZO_DictionarySize);

        reader->r(_LZO_Dictionary, _LZO_DictionarySize);
        core::vfs_access::r_close(reader);

        Msg("using LZO-dictionary \"%s\"", file_name);
    }
    else
    {
        Msg("\"%s\" not found", file_name);
    }

    initialized = true;
}

//------------------------------------------------------------------------------

void rtc9_uninitialize()
{
    if (_LZO_Dictionary)
    {
        xr_free(_LZO_Dictionary);

        _LZO_Dictionary = nullptr;
        _LZO_DictionarySize = 0;
    }
}

//------------------------------------------------------------------------------

u32 rtc9_csize(u32 in)
{
    VERIFY(in);
    return static_cast<u32>(lzokay::compress_worst_size(in));
}

//------------------------------------------------------------------------------

u32 rtc9_compress(void* dst, u32 dst_len, const void* src, u32 src_len)
{
    size_t out_size = 0;

    rtc9_initialize();

    [[maybe_unused]] const lzokay::EResult r = lzokay::compress(
        static_cast<const uint8_t*>(src), src_len, static_cast<uint8_t*>(dst), dst_len, out_size, rtc9_dict);

    VERIFY(r == lzokay::EResult::Success);

    return static_cast<u32>(out_size);
}

//------------------------------------------------------------------------------

u32 rtc9_decompress(void* dst, u32 dst_len, const void* src, u32 src_len)
{
    size_t out_size = 0;

    rtc9_initialize();

    [[maybe_unused]] const lzokay::EResult r =
        lzokay::decompress(static_cast<const uint8_t*>(src), src_len, static_cast<uint8_t*>(dst), dst_len, out_size);

    VERIFY(r == lzokay::EResult::Success);

    return static_cast<u32>(out_size);
}
