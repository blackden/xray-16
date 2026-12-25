// CTest `ai_level_graph` (PR #88): regression test verifying CLevelGraph::Initialize(IReader&)
// handles unaligned (1..7 byte offset, including 4B chunk-aligned) level.ai buffers without CHeader alignment UB.

#include "common/xr_test.hpp"

#include "Common/Common.hpp"
#include "core/xrCore.h"
#include "vfs/vfs.h"
#include "xrAICore/Navigation/level_graph.h"

#include <array>
#include <cstring>

namespace
{
void verify_unaligned_level_graph(u32 version, size_t node_size)
{
    hdrNODES expected{};
    expected.version = version;
    expected.count = 2u;
    expected.size = 0.7f;
    expected.size_y = 0.1f;
    expected.aabb.set(-10.0f, -2.5f, -20.0f, 10.0f, 5.5f, 20.0f);
    expected.guid.g[0] = 0x0123456789ABCDEFull;
    expected.guid.g[1] = 0xFEDCBA9876543210ull;

    const size_t payload_size = sizeof(hdrNODES) + expected.count * node_size;

    for (size_t offset = 1; offset < 8; ++offset)
    {
        alignas(8) std::array<u8, 256> raw{};
        std::memcpy(raw.data() + offset, &expected, sizeof(hdrNODES));

        IReader stream(raw.data() + offset, payload_size);
        CLevelGraph graph(stream);

        CHECK_EQ(graph.header().version(), expected.version);
        CHECK_EQ(graph.header().vertex_count(), expected.count);
        CHECK(graph.header().cell_size() == expected.size);
        CHECK(graph.header().factor_y() == expected.size_y);
        CHECK(graph.header().box().vMin.similar(expected.aabb.vMin));
        CHECK(graph.header().box().vMax.similar(expected.aabb.vMax));
        CHECK_EQ(graph.header().guid().g[0], expected.guid.g[0]);
        CHECK_EQ(graph.header().guid().g[1], expected.guid.g[1]);
        CHECK(graph.valid_vertex_id(0));
        CHECK(graph.valid_vertex_id(1));
        CHECK(!graph.valid_vertex_id(2));
    }
}
} // namespace

int main()
{
    Core.Initialize("ai_level_graph", "", /*init_fs=*/false);

    verify_unaligned_level_graph(XRAI_VERSION_CS_COP, sizeof(NodeCompressed10));
    verify_unaligned_level_graph(XRAI_CURRENT_VERSION, sizeof(NodeCompressed));

    Core._destroy();
    return xr_test::finish("ai_level_graph");
}
