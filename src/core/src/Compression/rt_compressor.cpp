#include "stdafx.h"
#pragma hdrstop

#include <lzokay.hpp>

thread_local lzokay::Dict<> rtc_dict;

void rtc_initialize() {}

u32 rtc_csize(u32 in)
{
    VERIFY(in);
    return static_cast<u32>(lzokay::compress_worst_size(in));
}

size_t rtc_compress(void* dst, size_t dst_len, const void* src, size_t src_len)
{
    size_t out_size = 0;
    [[maybe_unused]] const lzokay::EResult r = lzokay::compress(
        static_cast<const uint8_t*>(src), src_len, static_cast<uint8_t*>(dst), dst_len, out_size, rtc_dict);
    VERIFY(r == lzokay::EResult::Success);
    return out_size;
}

size_t rtc_decompress(void* dst, size_t dst_len, const void* src, size_t src_len)
{
    size_t out_size = 0;
    [[maybe_unused]] const lzokay::EResult r =
        lzokay::decompress(static_cast<const uint8_t*>(src), src_len, static_cast<uint8_t*>(dst), dst_len, out_size);
    VERIFY(r == lzokay::EResult::Success);
    return out_size;
}
