// CTest `cdb_raycast` (M2.3 #25): CDB::MODEL (OPCODE AABB tree) + CDB::COLLIDER::ray_query.
//  - hit / miss, `range`, barycentric `u`/`v`, triangle `id`, copied verts and material bits
//  - r_range clipping, OPT_CULL (back faces skipped), OPT_ONLYNEAREST, OPT_ONLYFIRST
//  - a 16x16 grid floor hit by many rays: each ray must find exactly the triangle under it
//  - MODEL / COLLIDER / Core torn down so ASan / LSan see no leak

#include "common/xr_test.hpp"

#include "core/xrCore.h"
#include "cdb/xrCDB.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

namespace
{
Fvector V(float x, float y, float z)
{
    Fvector v;
    v.set(x, y, z);
    return v;
}

CDB::TRI Tri(u32 a, u32 b, u32 c, u32 material)
{
    CDB::TRI t{};
    t.verts[0] = a;
    t.verts[1] = b;
    t.verts[2] = c;
    t.material = material;
    return t;
}

// Two 10x10 quads over x,z in [0,10]: a floor at y = 0 (tris 0, 1) and a ceiling at y = 5
// (tris 2, 3). All four face +Y (CCW seen from above): a ray going down hits front faces, a ray
// going up hits back faces.
//   tri 0 / 2: (0,0) (0,10) (10,0)   -> covers x + z <= 10
//   tri 1 / 3: (10,10) (10,0) (0,10) -> covers x + z >= 10
constexpr float kCeilingY = 5.f;
constexpr u32 kFloorMaterial = 7;
constexpr u32 kCeilingMaterial = 9;

std::unique_ptr<CDB::MODEL> BuildTwoQuads()
{
    std::vector<Fvector> verts;
    for (const float y : {0.f, kCeilingY})
    {
        verts.push_back(V(0, y, 0));   // +0
        verts.push_back(V(0, y, 10));  // +1
        verts.push_back(V(10, y, 0));  // +2
        verts.push_back(V(10, y, 10)); // +3
    }
    std::vector<CDB::TRI> tris = {
        Tri(0, 1, 2, kFloorMaterial),
        Tri(3, 2, 1, kFloorMaterial),
        Tri(4, 5, 6, kCeilingMaterial),
        Tri(7, 6, 5, kCeilingMaterial),
    };
    auto model = std::make_unique<CDB::MODEL>();
    model->build(verts.data(), static_cast<u32>(verts.size()), tris.data(), static_cast<u32>(tris.size()));
    // build() copies: the caller's arrays may go away.
    verts.assign(verts.size(), V(-1, -1, -1));
    return model;
}

const CDB::RESULT* FindId(CDB::COLLIDER& c, int id)
{
    for (size_t i = 0; i < c.r_count(); ++i)
    {
        if (c.r_begin()[i].id == id)
            return &c.r_begin()[i];
    }
    return nullptr;
}

const Fvector kDown = V(0, -1, 0);
const Fvector kUp = V(0, 1, 0);

void test_model_built(const CDB::MODEL& m)
{
    CHECK(m.get_verts_count() == 8u);
    CHECK(m.get_tris_count() == 4u);
    CHECK_NEAR(m.get_verts()[7].x, 10.0, 0.0); // own copy, not clobbered by the caller
    CHECK(m.get_tris()[1].material == kFloorMaterial);
}

void test_hit_all_range_uv_id(const CDB::MODEL& m)
{
    CDB::COLLIDER c;
    // From above, straight down through (x=2, z=3): ceiling at 5, floor at 10.
    c.ray_query(0, &m, V(2, 10, 3), kDown, 100.f);
    CHECK(c.r_count() == 2u);

    const CDB::RESULT* ceiling = FindId(c, 2);
    const CDB::RESULT* floor = FindId(c, 0);
    CHECK(ceiling != nullptr);
    CHECK(floor != nullptr);
    if (floor)
    {
        CHECK_NEAR(floor->range, 10.0, 1e-4);
        // hit = p0 + u * (p1 - p0) + v * (p2 - p0); p1 - p0 = (0,0,10), p2 - p0 = (10,0,0).
        CHECK_NEAR(floor->u, 0.3, 1e-5);
        CHECK_NEAR(floor->v, 0.2, 1e-5);
        CHECK(floor->material == kFloorMaterial);
        CHECK_NEAR(floor->verts[0].x, 0.0, 0.0);
        CHECK_NEAR(floor->verts[1].z, 10.0, 0.0);
        CHECK_NEAR(floor->verts[2].x, 10.0, 0.0);
        CHECK_NEAR(floor->verts[2].y, 0.0, 0.0);
    }
    if (ceiling)
    {
        CHECK_NEAR(ceiling->range, 5.0, 1e-4);
        CHECK_NEAR(ceiling->u, 0.3, 1e-5);
        CHECK_NEAR(ceiling->v, 0.2, 1e-5);
        CHECK(ceiling->material == kCeilingMaterial);
        CHECK_NEAR(ceiling->verts[0].y, kCeilingY, 0.0);
    }

    // Second triangle of the quad: (x=8, z=9) -> tri 1, p0 = (10,0,10), edges (0,0,-10), (-10,0,0).
    c.ray_query(0, &m, V(8, 1, 9), kDown, 100.f);
    CHECK(c.r_count() == 1u);
    if (c.r_count() == 1)
    {
        const CDB::RESULT& r = c.r_begin()[0];
        CHECK(r.id == 1);
        CHECK_NEAR(r.range, 1.0, 1e-4);
        CHECK_NEAR(r.u, 0.1, 1e-5);
        CHECK_NEAR(r.v, 0.2, 1e-5);
    }

    // Hit point reconstructed from (u, v) matches the ray point.
    c.ray_query(0, &m, V(3.25f, 2, 4.5f), kDown, 100.f);
    CHECK(c.r_count() == 1u);
    if (c.r_count() == 1)
    {
        const CDB::RESULT& r = c.r_begin()[0];
        Fvector e1, e2, p;
        e1.sub(r.verts[1], r.verts[0]);
        e2.sub(r.verts[2], r.verts[0]);
        p.set(r.verts[0]).mad(e1, r.u).mad(e2, r.v);
        CHECK_NEAR(p.x, 3.25, 1e-4);
        CHECK_NEAR(p.z, 4.5, 1e-4);
        CHECK_NEAR(r.range, 2.0, 1e-4);
    }
}

void test_miss(const CDB::MODEL& m)
{
    CDB::COLLIDER c;
    c.ray_query(0, &m, V(20, 10, 20), kDown, 100.f); // outside the footprint
    CHECK(c.r_count() == 0u);
    c.ray_query(0, &m, V(2, 10, 3), kUp, 100.f); // above everything, pointing away
    CHECK(c.r_count() == 0u);
    c.ray_query(0, &m, V(-5, 2, 3), V(0, 0, 1), 100.f); // parallel to the planes, between them
    CHECK(c.r_count() == 0u);
    c.ray_query(0, &m, V(-1, 1, 3), V(-1, 0, 0), 100.f); // starts outside, goes away
    CHECK(c.r_count() == 0u);

    // Results do not stick around: a hit followed by a miss leaves nothing.
    c.ray_query(0, &m, V(2, 10, 3), kDown, 100.f);
    CHECK(c.r_count() == 2u);
    c.ray_query(0, &m, V(20, 10, 20), kDown, 100.f);
    CHECK(c.r_count() == 0u);
}

void test_range_clipping(const CDB::MODEL& m)
{
    CDB::COLLIDER c;
    c.ray_query(0, &m, V(2, 10, 3), kDown, 7.f); // reaches the ceiling (5), not the floor (10)
    CHECK(c.r_count() == 1u);
    if (c.r_count() == 1)
        CHECK(c.r_begin()[0].id == 2);

    c.ray_query(0, &m, V(2, 10, 3), kDown, 4.f); // stops short of everything
    CHECK(c.r_count() == 0u);

    // Origin exactly on the ceiling plane: range 0 is not a hit, the floor still is.
    c.ray_query(0, &m, V(2, kCeilingY, 3), kDown, 100.f);
    CHECK(c.r_count() == 1u);
    if (c.r_count() == 1)
    {
        CHECK(c.r_begin()[0].id == 0);
        CHECK_NEAR(c.r_begin()[0].range, kCeilingY, 1e-4);
    }
}

void test_cull(const CDB::MODEL& m)
{
    CDB::COLLIDER c;
    // Down: front faces, culling keeps both.
    c.ray_query(CDB::OPT_CULL, &m, V(2, 10, 3), kDown, 100.f);
    CHECK(c.r_count() == 2u);

    // Up from below the floor: only back faces in the way.
    c.ray_query(CDB::OPT_CULL, &m, V(2, -1, 3), kUp, 100.f);
    CHECK(c.r_count() == 0u);
    c.ray_query(0, &m, V(2, -1, 3), kUp, 100.f); // same ray without culling sees both
    CHECK(c.r_count() == 2u);
    if (const CDB::RESULT* floor = FindId(c, 0))
        CHECK_NEAR(floor->range, 1.0, 1e-4);
    if (const CDB::RESULT* ceiling = FindId(c, 2))
        CHECK_NEAR(ceiling->range, 6.0, 1e-4);

    // Cull + nearest from between the planes going up: the ceiling back face is skipped.
    c.ray_query(CDB::OPT_CULL | CDB::OPT_ONLYNEAREST, &m, V(2, 1, 3), kUp, 100.f);
    CHECK(c.r_count() == 0u);
}

void test_only_nearest_and_first(const CDB::MODEL& m)
{
    CDB::COLLIDER c;
    c.ray_query(CDB::OPT_ONLYNEAREST, &m, V(2, 10, 3), kDown, 100.f);
    CHECK(c.r_count() == 1u);
    if (c.r_count() == 1)
    {
        CHECK(c.r_begin()[0].id == 2);
        CHECK_NEAR(c.r_begin()[0].range, 5.0, 1e-4);
    }

    // From below, the nearest is the floor.
    c.ray_query(CDB::OPT_ONLYNEAREST, &m, V(8, -2, 9), kUp, 100.f);
    CHECK(c.r_count() == 1u);
    if (c.r_count() == 1)
    {
        CHECK(c.r_begin()[0].id == 1);
        CHECK_NEAR(c.r_begin()[0].range, 2.0, 1e-4);
    }

    // ONLYFIRST: any one hit, then stop.
    c.ray_query(CDB::OPT_ONLYFIRST, &m, V(2, 10, 3), kDown, 100.f);
    CHECK(c.r_count() == 1u);
    c.ray_query(CDB::OPT_ONLYFIRST | CDB::OPT_ONLYNEAREST, &m, V(2, 10, 3), kDown, 100.f);
    CHECK(c.r_count() == 1u);
    c.ray_query(CDB::OPT_ONLYFIRST, &m, V(20, 10, 20), kDown, 100.f);
    CHECK(c.r_count() == 0u);
}

// N x N unit cells over x,z in [0,N], two triangles per cell, y = 0, all facing +Y.
// Cell (i, j) -> tris 2 * (j * N + i) (lower-left half, fx + fz < 1) and +1 (upper-right half).
constexpr u32 kGrid = 16;

void test_grid_every_cell()
{
    std::vector<Fvector> verts;
    for (u32 j = 0; j <= kGrid; ++j)
        for (u32 i = 0; i <= kGrid; ++i)
            verts.push_back(V(static_cast<float>(i), 0, static_cast<float>(j)));
    const auto at = [](u32 i, u32 j) { return j * (kGrid + 1) + i; };
    std::vector<CDB::TRI> tris;
    for (u32 j = 0; j < kGrid; ++j)
    {
        for (u32 i = 0; i < kGrid; ++i)
        {
            const u32 cell = j * kGrid + i;
            tris.push_back(Tri(at(i, j), at(i, j + 1), at(i + 1, j), cell % 16));
            tris.push_back(Tri(at(i + 1, j + 1), at(i + 1, j), at(i, j + 1), cell % 16));
        }
    }

    CDB::MODEL m;
    m.build(verts.data(), static_cast<u32>(verts.size()), tris.data(), static_cast<u32>(tris.size()));
    CHECK(m.get_tris_count() == 2 * kGrid * kGrid);

    CDB::COLLIDER c;
    int wrong = 0;
    for (u32 j = 0; j < kGrid; ++j)
    {
        for (u32 i = 0; i < kGrid; ++i)
        {
            // One point inside each half of the cell, away from the shared diagonal.
            const struct
            {
                float fx, fz;
                u32 half;
            } probes[] = {{0.2f, 0.3f, 0}, {0.8f, 0.7f, 1}};
            for (const auto& p : probes)
            {
                const float x = static_cast<float>(i) + p.fx;
                const float z = static_cast<float>(j) + p.fz;
                c.ray_query(CDB::OPT_CULL | CDB::OPT_ONLYNEAREST, &m, V(x, 3, z), kDown, 50.f);
                const int expected = static_cast<int>(2 * (j * kGrid + i) + p.half);
                const bool ok = c.r_count() == 1 && c.r_begin()[0].id == expected &&
                                std::abs(c.r_begin()[0].range - 3.f) < 1e-4f &&
                                c.r_begin()[0].material == (j * kGrid + i) % 16;
                if (!ok && ++wrong <= 5)
                {
                    std::cerr << "  grid ray (" << x << ", " << z << "): count " << c.r_count() << ", id "
                              << (c.r_count() ? c.r_begin()[0].id : -1) << ", expected " << expected << "\n";
                }
            }
        }
    }
    CHECK(wrong == 0);

    // Slanted ray across the whole grid without culling: one hit, at the analytic point.
    const Fvector start = V(-3.8f, 4, 0.5f);
    Fvector dir = V(1, -1, 0);
    dir.normalize();
    c.ray_query(0, &m, start, dir, 100.f);
    CHECK(c.r_count() == 1u);
    if (c.r_count() == 1)
    {
        // Hits y = 0 at x = 0.2, z = 0.5 -> cell (0, 0), lower-left half, distance 4 * sqrt(2).
        CHECK(c.r_begin()[0].id == 0);
        CHECK_NEAR(c.r_begin()[0].range, 4.0 * 1.41421356, 1e-3);
    }
}

void test_collider_result_management()
{
    CDB::COLLIDER c;
    CHECK(c.r_count() == 0u);
    CDB::RESULT& r = c.r_add();
    r.id = 42;
    CHECK(c.r_count() == 1u);
    CHECK(c.r_get()->front().id == 42);
    c.r_free();
    CHECK(c.r_count() == 0u);
    c.r_add();
    c.r_clear();
    CHECK(c.r_count() == 0u);
}
} // namespace

int main()
{
    // MODEL::build() reads Core.Params (-mt_cdb), ray_query() reads CPU::HasSSE.
    Core.Initialize("cdb_raycast", "", /*init_fs=*/false);
    {
        const std::unique_ptr<CDB::MODEL> model = BuildTwoQuads();
        test_model_built(*model);
        test_hit_all_range_uv_id(*model);
        test_miss(*model);
        test_range_clipping(*model);
        test_cull(*model);
        test_only_nearest_and_first(*model);
        test_grid_every_cell();
        test_collider_result_management();
    }
    Core._destroy();
    return xr_test::finish("cdb_raycast");
}
