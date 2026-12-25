#include "fuzz_harnesses.hpp"

#include "core/xrCore.h"

// Minimal CInifile stub for Common/GUID.hpp inside Common/LevelStructure.hpp so
// fuzz_level_node stays pure L0 core + math without pulling in xrVfs.
class CInifile
{
public:
    u64 r_u64(const char*, const char*);
    void w_u64(const char*, const char*, u64);
};

#include "Common/LevelStructure.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <new>

namespace xray::fuzz
{
namespace
{
template <typename Node> Node UnalignedCopy(const uint8_t* data, size_t size, size_t offset) noexcept
{
    alignas(8) std::array<u8, 64> raw{};
    const size_t n = std::min(size, sizeof(Node));
    if (n > 0)
        std::memcpy(raw.data() + offset, data, n);
    Node out{};
    std::memcpy(&out, raw.data() + offset, sizeof(Node));
    return out;
}
} // namespace

int RunLevelNode(const uint8_t* data, size_t size)
{
    if (!data && size > 0)
        return 0;

    const size_t offset = size & 3u;
    volatile u64 sink = 0;

    {
        const NodePosition4 p4 = UnalignedCopy<NodePosition4>(data, size, offset);
        const u32 row = (size > 0 ? static_cast<u32>(data[0]) : 0u) + 1u;
        sink ^= p4.xz();
        sink ^= p4.y();
        sink ^= p4.x(row);
        sink ^= p4.z(row);
        NodePosition12 p12(p4);
        sink ^= p12.xz();
        sink ^= p12.y();
    }

    {
        const NodeCompressed7 n7 = UnalignedCopy<NodeCompressed7>(data, size, offset);
        for (u8 i = 0; i < 4; ++i)
        {
            sink ^= n7.link(i);
            sink ^= n7.cover.cover(i);
        }
        sink ^= n7.p.xz();
        sink ^= n7.p.y();

        NodeCompressed13 n13{};
        n13 = n7;
        for (u8 i = 0; i < 4; ++i)
            sink ^= n13.link(i);
    }

    {
        const NodeCompressed10 n10 = UnalignedCopy<NodeCompressed10>(data, size, offset);
        NodeCompressed13 n13{};
        n13 = n10;
        for (u8 i = 0; i < 4; ++i)
        {
            sink ^= n10.link(i);
            sink ^= n10.high.cover(i);
            sink ^= n10.low.cover(i);
            sink ^= n13.link(i);
        }
    }

    {
        const NodeCompressed11 n11 = UnalignedCopy<NodeCompressed11>(data, size, offset);
        NodeCompressed13 n13{};
        n13 = n11;
        for (u8 i = 0; i < 4; ++i)
        {
            sink ^= n11.link(i);
            sink ^= n13.link(i);
        }
    }

    {
        const NodeCompressed12 n12 = UnalignedCopy<NodeCompressed12>(data, size, offset);
        NodeCompressed13 n13{};
        n13 = n12;
        for (u8 i = 0; i < 4; ++i)
        {
            sink ^= n12.link(i);
            sink ^= n13.link(i);
        }
    }

    {
        NodeCompressed13 n13 = UnalignedCopy<NodeCompressed13>(data, size, offset);
        for (u8 i = 0; i < 4; ++i)
            sink ^= n13.link(i);
        if (size >= 4)
        {
            u32 v = 0;
            std::memcpy(&v, data, sizeof(v));
            n13.link(static_cast<u8>(size & 3u), v);
            sink ^= n13.link(static_cast<u8>(size & 3u));
        }
    }

    return 0;
}
} // namespace xray::fuzz

#ifndef XRAY_CORPUS_REPLAY
extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    return xray::fuzz::RunLevelNode(data, size);
}
#endif
