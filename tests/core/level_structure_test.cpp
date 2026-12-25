// CTest `core_level_structure` (M5.0 S1 #70): regression net for unaligned packed access
// in `Common/LevelStructure.hpp` (`NodePosition4`, `NodeCompressed7..13`) under strict-aliasing
// and UBSan `-O2`.

#include "common/xr_test.hpp"

#include "core/xrCore.h"

// `Common/LevelStructure.hpp` includes `Common/GUID.hpp`, whose inline `LoadLTX`/`SaveLTX`
// helpers reference `CInifile` (defined in `xrVfs`). Provide a minimal stub declaration so this
// L0 `xrCore` test compiles without introducing a `core -> vfs` dependency.
class CInifile
{
public:
    u64 r_u64(const char*, const char*);
    void w_u64(const char*, const char*, u64);
};

#include "Common/LevelStructure.hpp"

#include <array>
#include <cstring>
#include <new>

// Defined as global-namespace friends in LevelStructure.hpp so tests can populate private link/pos
// fields without modifying production access boundaries.
struct CNodePositionConverter
{
    static void set(NodePosition4& p, u32 xz, u16 y)
    {
        p.xz(xz);
        p.y(y);
    }
};

struct CNodeCompressed
{
    template <typename Node> static void set_link(Node& n, u8 idx, u32 val) { n.link(idx, val); }
};

namespace
{
static_assert(alignof(NodePosition4) == 1);
static_assert(alignof(NodeCompressed7) == 1);
static_assert(alignof(NodeCompressed10) == 1);
static_assert(alignof(NodeCompressed11) == 1);
static_assert(alignof(NodeCompressed12) == 1);
static_assert(alignof(NodeCompressed13) == 1);

constexpr u8 kCanary = 0xA5;

template <typename Node> void verify_node_links_at_offset(size_t offset)
{
    alignas(8) std::array<u8, 64> raw{};
    raw.fill(kCanary);

    auto* node = ::new (raw.data() + offset) Node{};
    std::memset(node, 0, sizeof(Node));
    node->high.cover0 = 0xB;
    node->high.cover3 = 0x7;
    node->low.cover1 = 0x5;
    node->low.cover2 = 0xD;
    node->plane = 0xBEEF;

    constexpr u32 mask = Node::LINK_MASK;
    const std::array<u32, 4> patternA = {
        mask,
        0x55555555u & mask,
        0x2AAAAAAAu & mask,
        1u,
    };
    const std::array<u32, 4> patternB = {
        0u,
        mask,
        (mask ^ 0x12345u) & mask,
        0x3FFFFFFu & mask,
    };

    for (u8 i = 0; i < 4; ++i)
        CNodeCompressed::set_link(*node, i, patternA[i]);

    for (u8 i = 0; i < 4; ++i)
        CHECK_EQ(node->link(i), patternA[i]);

    // Overwriting single links must not clobber adjacent links or fields.
    for (u8 i = 0; i < 4; ++i)
    {
        CNodeCompressed::set_link(*node, i, patternB[i]);
        for (u8 j = 0; j < 4; ++j)
        {
            const u32 expected = (j <= i) ? patternB[j] : patternA[j];
            CHECK_EQ(node->link(j), expected);
        }
    }

    CHECK_EQ(node->high.cover0, u16(0xB));
    CHECK_EQ(node->high.cover3, u16(0x7));
    CHECK_EQ(node->low.cover1, u16(0x5));
    CHECK_EQ(node->low.cover2, u16(0xD));
    CHECK_EQ(u16(node->plane), u16(0xBEEF));

    for (size_t i = 0; i < offset; ++i)
        CHECK_EQ(raw[i], kCanary);
    for (size_t i = offset + sizeof(Node); i < raw.size(); ++i)
        CHECK_EQ(raw[i], kCanary);
}

void test_node_position4_unaligned()
{
    for (size_t offset = 0; offset < 4; ++offset)
    {
        alignas(8) std::array<u8, 16> raw{};
        raw.fill(kCanary);

        auto* pos = ::new (raw.data() + offset) NodePosition4{};
        const u32 expected_xz = 0xABCDEFu & NodePosition4::MAX_XZ;
        const u16 expected_y = 0x1234u;
        CNodePositionConverter::set(*pos, expected_xz, expected_y);

        CHECK_EQ(pos->xz(), expected_xz);
        CHECK_EQ(pos->y(), u32(expected_y));
        CHECK_EQ(pos->x(1024), expected_xz / 1024);
        CHECK_EQ(pos->z(1024), expected_xz % 1024);

        for (size_t i = 0; i < offset; ++i)
            CHECK_EQ(raw[i], kCanary);
        for (size_t i = offset + sizeof(NodePosition4); i < raw.size(); ++i)
            CHECK_EQ(raw[i], kCanary);
    }
}

void test_unaligned_buffers_all_node_formats()
{
    for (size_t offset = 0; offset < 4; ++offset)
    {
        verify_node_links_at_offset<NodeCompressed10>(offset);
        verify_node_links_at_offset<NodeCompressed11>(offset);
        verify_node_links_at_offset<NodeCompressed12>(offset);
        verify_node_links_at_offset<NodeCompressed13>(offset);
    }
}

template <typename Node> void verify_packed_array()
{
    std::array<Node, 8> nodes{};
    std::memset(nodes.data(), 0, sizeof(nodes));

    for (size_t idx = 0; idx < nodes.size(); ++idx)
    {
        const u32 base = static_cast<u32>((idx + 1) * 0x13579u);
        for (u8 l = 0; l < 4; ++l)
            CNodeCompressed::set_link(nodes[idx], l, (base + l * 0x11111u) & Node::LINK_MASK);
        nodes[idx].plane = static_cast<u16>(0x100u + idx);
        nodes[idx].high.cover0 = static_cast<u16>(idx & 0xFu);
    }

    for (size_t idx = 0; idx < nodes.size(); ++idx)
    {
        const u32 base = static_cast<u32>((idx + 1) * 0x13579u);
        for (u8 l = 0; l < 4; ++l)
            CHECK_EQ(nodes[idx].link(l), (base + l * 0x11111u) & Node::LINK_MASK);
        CHECK_EQ(u16(nodes[idx].plane), static_cast<u16>(0x100u + idx));
        CHECK_EQ(nodes[idx].high.cover0, static_cast<u16>(idx & 0xFu));
    }
}

void test_packed_arrays()
{
    verify_packed_array<NodeCompressed10>();
    verify_packed_array<NodeCompressed11>();
    verify_packed_array<NodeCompressed12>();
    verify_packed_array<NodeCompressed13>();
}

void test_node7_to_node13_conversion()
{
    // Pack NodeCompressed7 bytes in an unaligned buffer and convert to NodeCompressed13.
    alignas(8) std::array<u8, 64> raw{};
    raw.fill(0);
    auto* n7 = ::new (raw.data() + 3) NodeCompressed7{};
    std::memset(n7, 0, sizeof(NodeCompressed7));

    // Use NodeCompressed10's identical 23-bit link layout to populate n7.data safely.
    NodeCompressed10 tmp10{};
    std::memset(&tmp10, 0, sizeof(tmp10));
    constexpr u32 l0 = 0x7FFFFFu;
    constexpr u32 l1 = 0x555555u;
    constexpr u32 l2 = 0x2AAAAAu;
    constexpr u32 l3 = 0x012345u;
    CNodeCompressed::set_link(tmp10, 0, l0);
    CNodeCompressed::set_link(tmp10, 1, l1);
    CNodeCompressed::set_link(tmp10, 2, l2);
    CNodeCompressed::set_link(tmp10, 3, l3);
    std::memcpy(n7->data, tmp10.data, sizeof(n7->data));
    n7->cover.cover2 = 0x9;
    n7->plane = 0x4321;
    CNodePositionConverter::set(n7->p, 0x765432u, 0x89ABu);

    NodeCompressed13 n13{};
    n13 = *n7;
    CHECK_EQ(n13.link(0), l0);
    CHECK_EQ(n13.link(1), l1);
    CHECK_EQ(n13.link(2), l2);
    CHECK_EQ(n13.link(3), l3);
    CHECK_EQ(n13.high.cover2, u16(0x9));
    CHECK_EQ(n13.low.cover2, u16(0x9));
    CHECK_EQ(u16(n13.plane), u16(0x4321));
    CHECK_EQ(n13.p.xz(), u32(0x765432u));
    CHECK_EQ(n13.p.y(), u32(0x89ABu));
}

void test_hdrnodes_unaligned_load()
{
    // Regression test for CLevelGraph::Initialize reading hdrNODES from a 4B/unaligned stream buffer.
    hdrNODES expected{};
    expected.version = 10u;
    expected.count = 6464u;
    expected.size = 0.7f;
    expected.size_y = 0.1f;
    expected.aabb.set(-10.0f, -2.5f, -20.0f, 10.0f, 5.5f, 20.0f);
    expected.guid.g[0] = 0x0123456789ABCDEFull;
    expected.guid.g[1] = 0xFEDCBA9876543210ull;

    for (size_t offset = 0; offset < 8; ++offset)
    {
        alignas(8) std::array<u8, sizeof(hdrNODES) + 16> raw{};
        raw.fill(kCanary);
        std::memcpy(raw.data() + offset, &expected, sizeof(hdrNODES));

        hdrNODES loaded{};
        std::memcpy(&loaded, raw.data() + offset, sizeof(hdrNODES));
        CHECK_EQ(loaded.version, expected.version);
        CHECK_EQ(loaded.count, expected.count);
        CHECK(loaded.size == expected.size);
        CHECK(loaded.size_y == expected.size_y);
        CHECK(loaded.aabb.vMin.similar(expected.aabb.vMin));
        CHECK(loaded.aabb.vMax.similar(expected.aabb.vMax));
        CHECK_EQ(loaded.guid.g[0], expected.guid.g[0]);
        CHECK_EQ(loaded.guid.g[1], expected.guid.g[1]);
    }
}
} // namespace

int main()
{
    test_node_position4_unaligned();
    test_unaligned_buffers_all_node_formats();
    test_packed_arrays();
    test_node7_to_node13_conversion();
    test_hdrnodes_unaligned_load();
    return xr_test::finish("core_level_structure");
}
