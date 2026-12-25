#include "fuzz_harnesses.hpp"

#include "core/xrCore.h"
#include "core/FS.h"
#include "vfs/LocatorAPI.h"
#include "vfs/xr_ini.h"

#include <cstdlib>
#include <cstring>

namespace xray::fuzz
{
namespace
{
struct ChunkEnvelopeScan
{
    size_t valid_end = 0;
    bool has_file_table = false;
    bool has_ini_header = false;
};

ChunkEnvelopeScan ScanValidUncompressedPrefix(const uint8_t* data, size_t size) noexcept
{
    ChunkEnvelopeScan scan;
    size_t pos = 0;
    while (size >= pos + 8)
    {
        u32 id = 0;
        u32 len = 0;
        std::memcpy(&id, data + pos, sizeof(id));
        std::memcpy(&len, data + pos + 4, sizeof(len));

        // Do not feed untrusted compressed payloads into unbounded _decompressLZ.
        if ((id & CFS_CompressMark) != 0)
            break;

        const size_t remaining = size - pos - 8;
        if (static_cast<size_t>(len) > remaining)
            break;

        const u32 raw_id = id & ~CFS_CompressMark;
        if (raw_id == 1)
            scan.has_file_table = true;
        else if (raw_id == CFS_HeaderChunkID)
            scan.has_ini_header = true;

        pos += 8 + static_cast<size_t>(len);
    }
    scan.valid_end = pos;
    return scan;
}
} // namespace

int RunVfsHeader(const uint8_t* data, size_t size)
{
    if (!data && size > 0)
        return 0;

    static size_t iterations = 0;

    // 1. Direct non-fatal archive_file_header parsing on arbitrary stream bytes.
    {
        IReader raw(const_cast<uint8_t*>(data), size);
        CLocatorAPI::archive_file_header hdr{};
        size_t count = 0;
        while (CLocatorAPI::archive_file_header::TryParseArchiveHeader(raw, hdr) && count < 64)
            ++count;
    }

    // 2. In-memory IReader chunk scanning (find_chunk / open_chunk on IReader only).
    const ChunkEnvelopeScan scan = ScanValidUncompressedPrefix(data, size);
    if (scan.valid_end >= 8)
    {
        IReader chunk_stream(const_cast<uint8_t*>(data), scan.valid_end);

        if (scan.has_ini_header)
        {
            if (IReader* ini_chunk = chunk_stream.open_chunk(CFS_HeaderChunkID))
            {
                CInifile ini;
                CInifile::TryParse(ini_chunk, ini);
                ini_chunk->close();
            }
        }

        if (scan.has_file_table)
        {
            bool compressed = false;
            if (chunk_stream.find_chunk(1, &compressed) > 0 && !compressed)
            {
                if (IReader* tbl_chunk = chunk_stream.open_chunk(1))
                {
                    CLocatorAPI::archive_file_header entry{};
                    size_t count = 0;
                    while (CLocatorAPI::archive_file_header::TryParseArchiveHeader(*tbl_chunk, entry) && count < 64)
                        ++count;
                    tbl_chunk->close();
                }
            }
        }

        (void)chunk_stream.find_chunk(0, nullptr);
    }

    if ((++iterations & 1023u) == 0u)
        Memory.mem_compact();

    return 0;
}
} // namespace xray::fuzz

#ifndef XRAY_CORPUS_REPLAY
extern "C" int LLVMFuzzerInitialize(int*, char***)
{
    static bool initialized = false;
    if (!initialized)
    {
        initialized = true;
        Core.Initialize("fuzz_vfs", nullptr, false);
        std::atexit([] { Core._destroy(); });
    }
    return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    return xray::fuzz::RunVfsHeader(data, size);
}
#endif
