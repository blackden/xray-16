// CTest `ai_game_graph` (Issue #90): regression test verifying CGameGraph, CGameLevelCrossTable,
// CGameVertex, CEdge, and CLevelPoint handle unaligned (1..7 byte offset + odd stream offsets)
// game.graph buffers without alignment UB and round-trip identically via save().

#include "common/xr_test.hpp"

#include "Common/Common.hpp"
#include "core/FS.h"
#include "core/xrCore.h"
#include "vfs/vfs.h"
#include "xrAICore/Navigation/game_graph.h"

#include <array>
#include <cstring>

namespace
{
static_assert(sizeof(GameGraph::CGameVertex) == 42, "CGameVertex must be 42 bytes");
static_assert(sizeof(GameGraph::CEdge) == 6, "CEdge must be 6 bytes");
static_assert(sizeof(GameGraph::CLevelPoint) == 20 && alignof(GameGraph::CLevelPoint) == 1,
              "CLevelPoint must be 20B packed");
static_assert(CGameLevelCrossTable::CHeader::kDiskSize == 44, "Cross table disk header must be 44B");
static_assert(sizeof(CGameLevelCrossTable::CCell) == 6 && alignof(CGameLevelCrossTable::CCell) == 1,
              "CCell must be 6B packed");

void write_game_vertex(CMemoryWriter& w, const Fvector& local_pt, const Fvector& global_pt, u8 level_id,
                       u32 level_vertex_id, const std::array<u8, GameGraph::LOCATION_TYPE_COUNT>& types,
                       u32 edge_offset, u32 point_offset, u8 edge_count, u8 death_point_count)
{
    w.w_fvector3(local_pt);
    w.w_fvector3(global_pt);
    const u32 packed_level_and_node = (static_cast<u32>(level_id) & 0xFFu) | ((level_vertex_id & 0xFFFFFFu) << 8);
    w.w_u32(packed_level_and_node);
    w.w(types.data(), types.size());
    w.w_u32(edge_offset);
    w.w_u32(point_offset);
    w.w_u8(edge_count);
    w.w_u8(death_point_count);
}

void write_edge(CMemoryWriter& w, GameGraph::_GRAPH_ID vertex_id, float distance)
{
    w.w_u16(vertex_id);
    w.w_float(distance);
}

void write_level_point(CMemoryWriter& w, const Fvector& pt, u32 node_id, float distance)
{
    w.w_fvector3(pt);
    w.w_u32(node_id);
    w.w_float(distance);
}

void verify_unaligned_game_graph()
{
    constexpr u16 kVertexCount = 2;
    constexpr u32 kEdgeCount = 2;
    constexpr u32 kDeathPointCount = 2;
    constexpr GameGraph::_LEVEL_ID kLevelId = 7;

    xrGUID graph_guid{};
    graph_guid.g[0] = 0x1122334455667788ull;
    graph_guid.g[1] = 0x99AABBCCDDEEFF00ull;

    xrGUID level_guid{};
    level_guid.g[0] = 0xA1B2C3D4E5F60718ull;
    level_guid.g[1] = 0x2233445566778899ull;

    xrGUID ct_level_guid{};
    ct_level_guid.g[0] = 0x1111222233334444ull;
    ct_level_guid.g[1] = 0x5555666677778888ull;

    xrGUID ct_game_guid{};
    ct_game_guid.g[0] = 0x9999AAAABBBBCCCCull;
    ct_game_guid.g[1] = 0xDDDDEEEEFFFF0001ull;

    Fvector level_offset{};
    level_offset.set(1.5f, -2.5f, 3.25f);

    Fvector v0_local{}, v0_global{}, v1_local{}, v1_global{};
    v0_local.set(1.0f, 2.0f, 3.0f);
    v0_global.set(10.0f, 20.0f, 30.0f);
    v1_local.set(-4.0f, 5.0f, -6.0f);
    v1_global.set(-40.0f, 50.0f, -60.0f);

    Fvector lp0{}, lp1{};
    lp0.set(1.25f, 2.5f, 3.75f);
    lp1.set(-7.5f, 8.25f, 9.5f);

    CMemoryWriter payload;
    payload.w_u8(XRAI_VERSION_CS_COP);
    payload.w_u16(kVertexCount);
    payload.w_u32(kEdgeCount);
    payload.w_u32(kDeathPointCount);
    payload.w(&graph_guid, sizeof(graph_guid));
    payload.w_u8(1); // level_count

    // SLevel with odd-length name ("l01_ab" + '\0' = 7 bytes) and odd section ("sec1" + '\0' = 5 bytes)
    payload.w_stringZ("l01_ab");
    payload.w_fvector3(level_offset);
    payload.w_u8(kLevelId);
    payload.w_stringZ("sec1");
    payload.w(&level_guid, sizeof(level_guid));

    const u32 edges_base = static_cast<u32>(kVertexCount * sizeof(GameGraph::CGameVertex));
    const u32 points_base = edges_base + static_cast<u32>(kEdgeCount * sizeof(GameGraph::CEdge));

    write_game_vertex(payload, v0_local, v0_global, kLevelId, 111u, {1, 2, 3, 4}, edges_base, points_base, 1, 1);
    write_game_vertex(payload, v1_local, v1_global, kLevelId, 222u, {5, 6, 7, 8},
                      edges_base + static_cast<u32>(sizeof(GameGraph::CEdge)),
                      points_base + static_cast<u32>(sizeof(GameGraph::CLevelPoint)), 1, 1);

    write_edge(payload, 1, 12.5f);
    write_edge(payload, 0, 14.25f);

    write_level_point(payload, lp0, 101u, 0.5f);
    write_level_point(payload, lp1, 202u, 1.75f);

    const u32 cross_table_size = static_cast<u32>(sizeof(u32) + CGameLevelCrossTable::CHeader::kDiskSize +
                                                  2 * sizeof(CGameLevelCrossTable::CCell));
    payload.w_u32(cross_table_size);
    payload.w_u32(XRAI_VERSION_CS_COP);
    payload.w_u32(2u);
    payload.w_u32(kVertexCount);
    payload.w(&ct_level_guid, sizeof(ct_level_guid));
    payload.w(&ct_game_guid, sizeof(ct_game_guid));
    payload.w_u16(0);
    payload.w_float(3.5f);
    payload.w_u16(1);
    payload.w_float(7.25f);

    for (size_t offset = 1; offset < 8; ++offset)
    {
        alignas(8) std::array<u8, 512> raw{};
        R_ASSERT(offset + payload.size() <= raw.size());
        std::memcpy(raw.data() + offset, payload.pointer(), payload.size());

        IReader stream(raw.data() + offset, payload.size());
        CGameGraph graph(stream);

        CHECK_EQ(graph.header().version(), static_cast<u8>(XRAI_VERSION_CS_COP));
        CHECK_EQ(graph.header().vertex_count(), kVertexCount);
        CHECK_EQ(graph.header().edge_count(), kEdgeCount);
        CHECK_EQ(graph.header().death_point_count(), kDeathPointCount);
        CHECK_EQ(graph.header().guid().g[0], graph_guid.g[0]);
        CHECK_EQ(graph.header().guid().g[1], graph_guid.g[1]);
        CHECK(graph.header().level(kLevelId).offset().similar(level_offset));

        const auto* v0 = graph.vertex(0);
        const auto* v1 = graph.vertex(1);
        CHECK(v0->level_point().similar(v0_local));
        CHECK(v0->game_point().similar(v0_global));
        CHECK_EQ(v0->level_id(), kLevelId);
        CHECK_EQ(v0->level_vertex_id(), 111u);
        CHECK_EQ(v0->edge_count(), static_cast<u8>(1));
        CHECK_EQ(v0->edge_offset(), edges_base);
        CHECK_EQ(v0->death_point_count(), static_cast<u8>(1));
        CHECK_EQ(v0->death_point_offset(), points_base);

        CHECK(v1->level_point().similar(v1_local));
        CHECK(v1->game_point().similar(v1_global));
        CHECK_EQ(v1->level_id(), kLevelId);
        CHECK_EQ(v1->level_vertex_id(), 222u);

        CGameGraph::const_iterator e_it = nullptr;
        CGameGraph::const_iterator e_end = nullptr;
        graph.begin(0, e_it, e_end);
        CHECK_EQ(static_cast<size_t>(e_end - e_it), size_t{1});
        CHECK_EQ(graph.value(0, e_it), static_cast<GameGraph::_GRAPH_ID>(1));
        CHECK(graph.edge_weight(e_it) == 12.5f);
        CHECK(graph.distance(0, 1) == 12.5f);

        graph.begin(1, e_it, e_end);
        CHECK_EQ(static_cast<size_t>(e_end - e_it), size_t{1});
        CHECK_EQ(graph.value(1, e_it), static_cast<GameGraph::_GRAPH_ID>(0));
        CHECK(graph.edge_weight(e_it) == 14.25f);
        CHECK(graph.distance(1, 0) == 14.25f);

        CGameGraph::const_spawn_iterator s_it = nullptr;
        CGameGraph::const_spawn_iterator s_end = nullptr;
        graph.begin_spawn(0, s_it, s_end);
        CHECK_EQ(static_cast<size_t>(s_end - s_it), size_t{1});
        CHECK(s_it->level_point().similar(lp0));
        CHECK_EQ(s_it->level_vertex_id(), 101u);
        CHECK(s_it->distance() == 0.5f);

        graph.begin_spawn(1, s_it, s_end);
        CHECK_EQ(static_cast<size_t>(s_end - s_it), size_t{1});
        CHECK(s_it->level_point().similar(lp1));
        CHECK_EQ(s_it->level_vertex_id(), 202u);
        CHECK(s_it->distance() == 1.75f);

        graph.set_current_level(kLevelId);
        CHECK_EQ(graph.current_level_vertex(), static_cast<GameGraph::_GRAPH_ID>(0));
        CHECK_EQ(graph.cross_table().header().version(), static_cast<u32>(XRAI_VERSION_CS_COP));
        CHECK_EQ(graph.cross_table().header().level_vertex_count(), 2u);
        CHECK_EQ(graph.cross_table().header().game_vertex_count(), static_cast<u32>(kVertexCount));
        CHECK_EQ(graph.cross_table().header().level_guid().g[0], ct_level_guid.g[0]);
        CHECK_EQ(graph.cross_table().header().level_guid().g[1], ct_level_guid.g[1]);
        CHECK_EQ(graph.cross_table().header().game_guid().g[0], ct_game_guid.g[0]);
        CHECK_EQ(graph.cross_table().header().game_guid().g[1], ct_game_guid.g[1]);
        CHECK_EQ(graph.cross_table().vertex(0).game_vertex_id(), static_cast<GameGraph::_GRAPH_ID>(0));
        CHECK(graph.cross_table().vertex(0).distance() == 3.5f);
        CHECK_EQ(graph.cross_table().vertex(1).game_vertex_id(), static_cast<GameGraph::_GRAPH_ID>(1));
        CHECK(graph.cross_table().vertex(1).distance() == 7.25f);

        CMemoryWriter saved;
        graph.save(saved);
        CHECK_EQ(saved.size(), payload.size());
        CHECK_EQ(std::memcmp(saved.pointer(), payload.pointer(), payload.size()), 0);
    }
}
} // namespace

int main()
{
    Core.Initialize("ai_game_graph", "", /*init_fs=*/false);

    verify_unaligned_game_graph();

    Core._destroy();
    return xr_test::finish("ai_game_graph");
}
