#include "stdafx.h"
#include "core/Compression/lzo_compressor.h"

#include <lzokay.hpp>

int lzo_compress_dict(const void* input, u32 inputSize, void* output, u32& outputSize, void* /*workMem*/,
                      const void* /*dict*/, u32 /*dictSize*/)
{
    lzokay::Dict<> dict;
    size_t out_size = 0;
    const lzokay::EResult r = lzokay::compress(static_cast<const uint8_t*>(input), inputSize,
                                               static_cast<uint8_t*>(output), outputSize, out_size, dict);
    outputSize = static_cast<u32>(out_size);
    return static_cast<int>(r);
}

int lzo_decompress_dict(const void* input, u32 inputSize, void* output, u32& outputSize, void* /*workMem*/,
                        const void* /*dict*/, u32 /*dictSize*/)
{
    size_t out_size = 0;
    const lzokay::EResult r = lzokay::decompress(static_cast<const uint8_t*>(input), inputSize,
                                                 static_cast<uint8_t*>(output), outputSize, out_size);
    outputSize = static_cast<u32>(out_size);
    return static_cast<int>(r);
}

int lzo_initialize()
{
    return 0;
}

u32 lzo_get_workmem_size()
{
    return 65536u;
}
