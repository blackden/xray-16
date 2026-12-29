// CTest `cdb_raycast` (M2.3 #25): CDB::MODEL (OPCODE AABB tree) + CDB::COLLIDER::ray_query.
//  - hit / miss, `range`, barycentric `u`/`v`, triangle `id`, copied verts and material bits
//  - r_range clipping, OPT_CULL (back faces skipped), OPT_ONLYNEAREST, OPT_ONLYFIRST
//  - a 16x16 grid floor hit by many rays: each ray must find exactly the triangle under it
//  - MODEL / COLLIDER / Core torn down so ASan / LSan see no leak

#include "common/temp_dir.hpp"
#include "common/xr_test.hpp"

#include "core/xrCore.h"
#include "core/xrMemory.h"
#include "core/VfsHooks.h"
#include "vfs/vfs.h"
#include "vfs/xr_ini.h"
#include "Common/LevelStructure.hpp"
#include "math/_fbox.h"
#include "cdb/Frustum.h"
#include "cdb/ISpatial.h"
#include "cdb/xrCDB.h"
#include "cdb/xrXRC.h"
#include "cdb/xr_area.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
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

void AppendBox(std::vector<Fvector>& verts, std::vector<CDB::TRI>& tris, float x0, float y0, float z0, float x1,
               float y1, float z1, u32 material)
{
    const u32 b = static_cast<u32>(verts.size());
    verts.push_back(V(x0, y0, z0)); // +0
    verts.push_back(V(x1, y0, z0)); // +1
    verts.push_back(V(x0, y1, z0)); // +2
    verts.push_back(V(x1, y1, z0)); // +3
    verts.push_back(V(x0, y0, z1)); // +4
    verts.push_back(V(x1, y0, z1)); // +5
    verts.push_back(V(x0, y1, z1)); // +6
    verts.push_back(V(x1, y1, z1)); // +7

    // Outward-facing triangles (in LH coordinates, (p1 - p0) x (p2 - p0) points outward).
    const u32 idx[12][3] = {
        {0, 4, 2}, {6, 2, 4}, // -X
        {1, 3, 5}, {7, 5, 3}, // +X
        {0, 1, 4}, {5, 4, 1}, // -Y
        {2, 6, 3}, {7, 3, 6}, // +Y
        {0, 2, 1}, {3, 1, 2}, // -Z
        {4, 5, 6}, {7, 6, 5}, // +Z
    };
    for (const auto& t : idx)
        tris.push_back(Tri(b + t[0], b + t[1], b + t[2], material));
}

// Grazing and axis-aligned rays where direction has zero component(s) and origin lies directly
// on AABB/triangle boundary coordinates (pos.k == box_min.k or box_max.k), exercising 0 * Inf = NaN
// guards in SIMD AABB intersection for both hits and clean misses.
void test_grazing_and_axis_aligned_boundary_rays()
{
    // 1. Closed [0, 8]^3 box: exact power-of-two bounds ensure mCenter +/- mExtents match [0, 8].
    std::vector<Fvector> boxVerts;
    std::vector<CDB::TRI> boxTris;
    AppendBox(boxVerts, boxTris, 0.f, 0.f, 0.f, 8.f, 8.f, 8.f, 3);
    CDB::MODEL box;
    box.build(boxVerts.data(), static_cast<u32>(boxVerts.size()), boxTris.data(), static_cast<u32>(boxTris.size()));

    struct GrazingHitCase
    {
        Fvector pos;
        Fvector dir;
        bool normalizeDir;
        double nearRange;
        double farRange;
    };
    constexpr double kSqrt2 = 1.4142135623730951;
    const GrazingHitCase hitCases[] = {
        // Two zero direction components + origin on root box_min / box_max boundary:
        {V(0, 12, 3), V(0, -1, 0), false, 4.0, 12.0}, // pos.x == box_min.x, D.x == D.z == 0
        {V(8, -4, 3), V(0, 1, 0), false, 4.0, 12.0},  // pos.x == box_max.x, D.x == D.z == 0
        {V(-4, 8, 3), V(1, 0, 0), false, 4.0, 12.0},  // pos.y == box_max.y, D.y == D.z == 0
        {V(12, 0, 3), V(-1, 0, 0), false, 4.0, 12.0}, // pos.y == box_min.y, D.y == D.z == 0
        {V(0, 3, -4), V(0, 0, 1), false, 4.0, 12.0},  // pos.x == box_min.x, D.x == D.y == 0
        {V(3, 8, 12), V(0, 0, -1), false, 4.0, 12.0}, // pos.y == box_max.y, D.x == D.y == 0
        {V(3, -4, 0), V(0, 1, 0), false, 4.0, 12.0},  // pos.z == box_min.z, D.x == D.z == 0
        {V(-4, 3, 8), V(1, 0, 0), false, 4.0, 12.0},  // pos.z == box_max.z, D.y == D.z == 0
        // One zero direction component + origin on box boundary (diagonal grazing):
        {V(-4, 8, 0), V(1, 0, 1), true, 4.0 * kSqrt2, 8.0 * kSqrt2}, // pos.y == box_max.y, pos.z == box_min.z, D.y == 0
        {V(0, -4, 1), V(0, 1, 1), true, 4.0 * kSqrt2, 7.0 * kSqrt2}, // pos.x == box_min.x, D.x == 0
    };

    CDB::COLLIDER c;
    for (const auto& tc : hitCases)
    {
        Fvector dir = tc.dir;
        if (tc.normalizeDir)
            dir.normalize();

        // Non-culled: enters front face at nearRange, exits back face at farRange.
        c.ray_query(0, &box, tc.pos, dir, 100.f);
        CHECK(c.r_count() == 2u);
        if (c.r_count() == 2u)
        {
            const double r0 = c.r_begin()[0].range;
            const double r1 = c.r_begin()[1].range;
            CHECK_NEAR(std::min(r0, r1), tc.nearRange, 1e-3);
            CHECK_NEAR(std::max(r0, r1), tc.farRange, 1e-3);
        }

        // Culled: skips back face, keeps only entry hit.
        c.ray_query(CDB::OPT_CULL, &box, tc.pos, dir, 100.f);
        CHECK(c.r_count() == 1u);
        if (c.r_count() == 1u)
            CHECK_NEAR(c.r_begin()[0].range, tc.nearRange, 1e-3);

        // OPT_ONLYNEAREST / OPT_ONLYFIRST also return one valid hit.
        c.ray_query(CDB::OPT_ONLYNEAREST, &box, tc.pos, dir, 100.f);
        CHECK(c.r_count() == 1u);
        if (c.r_count() == 1u)
            CHECK_NEAR(c.r_begin()[0].range, tc.nearRange, 1e-3);

        c.ray_query(CDB::OPT_CULL | CDB::OPT_ONLYFIRST, &box, tc.pos, dir, 100.f);
        CHECK(c.r_count() == 1u);
    }

    // Grazing clean misses on the [0, 8]^3 box (with D having zero components on AABB boundaries).
    struct GrazingMissCase
    {
        Fvector pos;
        Fvector dir;
        float range;
    };
    const GrazingMissCase missCases[] = {
        {V(0, 12, 3), V(0, 1, 0), 100.f},   // pos.x == box_min.x, above box, pointing +Y
        {V(8, -4, 3), V(0, -1, 0), 100.f},  // pos.x == box_max.x, below box, pointing -Y
        {V(-4, 8, 12), V(1, 0, 0), 100.f},  // pos.y == box_max.y, outside Z, pointing +X
        {V(0, 12, -2), V(0, -1, 0), 100.f}, // pos.x == box_min.x, outside Z, pointing -Y
        {V(0, 12, 3), V(0, -1, 0), 3.f},    // clipped before entry at range 4
    };
    for (const auto& mc : missCases)
    {
        for (const u32 opts : {u32{0}, u32{CDB::OPT_CULL}, u32{CDB::OPT_ONLYFIRST}, u32{CDB::OPT_ONLYNEAREST}})
        {
            c.ray_query(opts, &box, mc.pos, mc.dir, mc.range);
            CHECK(c.r_count() == 0u);
        }
    }

    // 2. Degenerate flat AABB (box_min.y == box_max.y == 0): coplanar grazing ray must cleanly miss,
    // while perpendicular boundary ray at pos.x == box_min.x must hit.
    std::vector<Fvector> flatVerts = {V(0, 0, 0), V(0, 0, 8), V(8, 0, 0), V(8, 0, 8)};
    std::vector<CDB::TRI> flatTris = {Tri(0, 1, 2, 1), Tri(3, 2, 1, 1)};
    CDB::MODEL flat;
    flat.build(flatVerts.data(), static_cast<u32>(flatVerts.size()), flatTris.data(),
               static_cast<u32>(flatTris.size()));

    c.ray_query(0, &flat, V(-4, 0, 3), V(1, 0, 0), 100.f);
    CHECK(c.r_count() == 0u);
    c.ray_query(CDB::OPT_CULL, &flat, V(0, 4, 3), V(0, -1, 0), 100.f);
    CHECK(c.r_count() == 1u);
    if (c.r_count() == 1u)
        CHECK_NEAR(c.r_begin()[0].range, 4.0, 1e-4);

    // 3. Nested/child AABB boundary: wide floor [-8, 8] + raised block [0, 8]x[2, 6]x[0, 8].
    // Ray at x = 0 grazes child box_min.x == 0 while hitting interior of floor.
    std::vector<Fvector> nestedVerts = {V(-8, 0, 0), V(-8, 0, 8), V(8, 0, 0), V(8, 0, 8)};
    std::vector<CDB::TRI> nestedTris = {Tri(0, 1, 2, 2), Tri(3, 2, 1, 2)};
    AppendBox(nestedVerts, nestedTris, 0.f, 2.f, 0.f, 8.f, 6.f, 8.f, 5);
    CDB::MODEL nested;
    nested.build(nestedVerts.data(), static_cast<u32>(nestedVerts.size()), nestedTris.data(),
                 static_cast<u32>(nestedTris.size()));

    c.ray_query(0, &nested, V(0, 10, 3), V(0, -1, 0), 100.f);
    CHECK(c.r_count() == 3u); // block top (range 4), block bottom (range 8), floor (range 10)
    c.ray_query(CDB::OPT_CULL | CDB::OPT_ONLYNEAREST, &nested, V(0, 10, 3), V(0, -1, 0), 100.f);
    CHECK(c.r_count() == 1u);
    if (c.r_count() == 1u)
        CHECK_NEAR(c.r_begin()[0].range, 4.0, 1e-4);

    c.ray_query(0, &nested, V(-2, 2, 3), V(1, 0, 0), 100.f); // pos.y == child box_min.y == 2
    CHECK(c.r_count() == 2u);
    c.ray_query(0, &nested, V(-2, 6, 10), V(1, 0, 0), 100.f); // pos.y == box_max.y == 6, outside Z
    CHECK(c.r_count() == 0u);
}

// 3D multi-layer grid (8 layers x 8x8 cells x 2 tris = 1024 tris) stressing deep SIMD AABB
// traversal across all option combinations (OPT_CULL, OPT_ONLYFIRST, OPT_ONLYNEAREST) for both
// axis-aligned (including boundary-grazing) and diagonal rays.
void test_multidepth_aabb_traversal_and_options()
{
    constexpr u32 kLayers = 8;
    constexpr u32 kCells = 8;
    std::vector<Fvector> verts;
    std::vector<CDB::TRI> tris;
    verts.reserve(kLayers * (kCells + 1) * (kCells + 1));
    tris.reserve(kLayers * kCells * kCells * 2);

    for (u32 layer = 0; layer < kLayers; ++layer)
    {
        const float y = static_cast<float>(layer * 2); // y = 0, 2, ..., 14
        const u32 base = static_cast<u32>(verts.size());
        for (u32 j = 0; j <= kCells; ++j)
            for (u32 i = 0; i <= kCells; ++i)
                verts.push_back(V(static_cast<float>(i), y, static_cast<float>(j)));

        const auto at = [base](u32 i, u32 j) { return base + j * (kCells + 1) + i; };
        // Even layers face +Y (front to downward rays); odd layers face -Y (front to upward rays).
        const bool faceUp = (layer % 2) == 0;
        for (u32 j = 0; j < kCells; ++j)
        {
            for (u32 i = 0; i < kCells; ++i)
            {
                if (faceUp)
                {
                    tris.push_back(Tri(at(i, j), at(i, j + 1), at(i + 1, j), layer));
                    tris.push_back(Tri(at(i + 1, j + 1), at(i + 1, j), at(i, j + 1), layer));
                }
                else
                {
                    tris.push_back(Tri(at(i, j), at(i + 1, j), at(i, j + 1), layer));
                    tris.push_back(Tri(at(i + 1, j + 1), at(i, j + 1), at(i + 1, j), layer));
                }
            }
        }
    }

    CDB::MODEL m;
    m.build(verts.data(), static_cast<u32>(verts.size()), tris.data(), static_cast<u32>(tris.size()));
    CHECK(m.get_tris_count() == kLayers * kCells * kCells * 2);

    struct MultiDepthRayCase
    {
        Fvector pos;
        Fvector dir;
        bool normalizeDir;
        double nearestAllRange;
        double nearestCulledRange;
        bool expectEvenFront; // true for downward rays, false for upward rays
    };

    const double diagScale3D = std::sqrt(0.25 * 0.25 + 1.0 + 0.25 * 0.25);
    const double diagScaleYZ = std::sqrt(1.0 + 0.25 * 0.25);
    const MultiDepthRayCase cases[] = {
        // Axis-aligned interior ray going down (-Y): hits y=14 (odd, range 4) first, y=12 (even, range 6) first front.
        {V(2.25f, 18.f, 3.25f), V(0, -1, 0), false, 4.0, 6.0, true},
        // Axis-aligned boundary-grazing ray at pos.x == box_min.x == 0 going down (-Y).
        {V(0.f, 18.f, 3.25f), V(0, -1, 0), false, 4.0, 6.0, true},
        // Axis-aligned boundary-grazing ray at pos.x == box_max.x == 8 going up (+Y): hits y=0 (even) then y=2 (odd).
        {V(8.f, -4.f, 3.25f), V(0, 1, 0), false, 4.0, 6.0, false},
        // 3D diagonal ray traversing all 8 layers cleanly inside cell interiors.
        {V(0.2f, 18.f, 0.3f), V(0.25f, -1.f, 0.25f), true, 4.0 * diagScale3D, 6.0 * diagScale3D, true},
        // Diagonal ray with D.x == 0 and pos.x == box_min.x == 0 traversing all 8 layers along the X=0 boundary.
        {V(0.f, 18.f, 0.3f), V(0.f, -1.f, 0.25f), true, 4.0 * diagScaleYZ, 6.0 * diagScaleYZ, true},
    };

    CDB::COLLIDER c;
    for (const auto& rc : cases)
    {
        Fvector dir = rc.dir;
        if (rc.normalizeDir)
            dir.normalize();

        // 0: all 8 layers hit (4 even + 4 odd).
        c.ray_query(0, &m, rc.pos, dir, 100.f);
        CHECK(c.r_count() == kLayers);

        // OPT_CULL: only the 4 front-facing layers hit.
        c.ray_query(CDB::OPT_CULL, &m, rc.pos, dir, 100.f);
        CHECK(c.r_count() == kLayers / 2);
        for (size_t i = 0; i < c.r_count(); ++i)
        {
            const bool isEven = (c.r_begin()[i].material % 2) == 0;
            CHECK(isEven == rc.expectEvenFront);
        }

        // OPT_ONLYNEAREST: nearest overall hit (back-facing layer 7 or 0).
        c.ray_query(CDB::OPT_ONLYNEAREST, &m, rc.pos, dir, 100.f);
        CHECK(c.r_count() == 1u);
        if (c.r_count() == 1u)
            CHECK_NEAR(c.r_begin()[0].range, rc.nearestAllRange, 1e-3);

        // OPT_CULL | OPT_ONLYNEAREST: skips closer back-facing layer, returns nearest front-facing layer.
        c.ray_query(CDB::OPT_CULL | CDB::OPT_ONLYNEAREST, &m, rc.pos, dir, 100.f);
        CHECK(c.r_count() == 1u);
        if (c.r_count() == 1u)
        {
            CHECK_NEAR(c.r_begin()[0].range, rc.nearestCulledRange, 1e-3);
            const bool isEven = (c.r_begin()[0].material % 2) == 0;
            CHECK(isEven == rc.expectEvenFront);
        }

        // OPT_ONLYFIRST variants: stop after 1 hit; with OPT_CULL that hit must be front-facing.
        for (const u32 firstOpts : {u32{CDB::OPT_ONLYFIRST}, u32{CDB::OPT_ONLYFIRST | CDB::OPT_ONLYNEAREST}})
        {
            c.ray_query(firstOpts, &m, rc.pos, dir, 100.f);
            CHECK(c.r_count() == 1u);

            c.ray_query(CDB::OPT_CULL | firstOpts, &m, rc.pos, dir, 100.f);
            CHECK(c.r_count() == 1u);
            if (c.r_count() == 1u)
            {
                const bool isEven = (c.r_begin()[0].material % 2) == 0;
                CHECK(isEven == rc.expectEvenFront);
            }
        }
    }
}

void test_unaligned_cform_build_and_load_geom()
{
    std::vector<Fvector> verts;
    for (const float y : {0.f, kCeilingY})
    {
        verts.push_back(V(0, y, 0));
        verts.push_back(V(0, y, 10));
        verts.push_back(V(10, y, 0));
        verts.push_back(V(10, y, 10));
    }
    std::vector<CDB::TRI> tris = {
        Tri(0, 1, 2, kFloorMaterial),
        Tri(3, 2, 1, kFloorMaterial),
        Tri(4, 5, 6, kCeilingMaterial),
        Tri(7, 6, 5, kCeilingMaterial),
    };

    const size_t vertsBytes = verts.size() * sizeof(Fvector);
    const size_t trisBytes = tris.size() * sizeof(CDB::TRI);
    alignas(8) u8 vertsBuf[8 * sizeof(Fvector) + 8]{};
    alignas(8) u8 trisBuf[4 * sizeof(CDB::TRI) + 8]{};

    for (size_t offset = 1; offset <= 7; ++offset)
    {
        const void* rawVerts = vertsBuf + offset;
        const void* rawTris = trisBuf + offset;
        std::memcpy(vertsBuf + offset, verts.data(), vertsBytes);
        std::memcpy(trisBuf + offset, tris.data(), trisBytes);

        {
            CDB::MODEL m;
            m.build(rawVerts, static_cast<u32>(verts.size()), rawTris, static_cast<u32>(tris.size()));
            CHECK(m.get_verts_count() == verts.size());
            CHECK(m.get_tris_count() == tris.size());
            CHECK_NEAR(m.get_verts()[7].x, 10.0, 0.0);
            CHECK(m.get_tris()[1].material == kFloorMaterial);

            CDB::COLLIDER c;
            c.ray_query(0, &m, V(2, 10, 3), kDown, 100.f);
            CHECK(c.r_count() == 2u);
            const CDB::RESULT* floor = FindId(c, 0);
            const CDB::RESULT* ceiling = FindId(c, 2);
            CHECK(floor != nullptr);
            CHECK(ceiling != nullptr);
            if (floor)
            {
                CHECK_NEAR(floor->range, 10.0, 1e-4);
                CHECK(floor->material == kFloorMaterial);
            }
            if (ceiling)
            {
                CHECK_NEAR(ceiling->range, 5.0, 1e-4);
                CHECK(ceiling->material == kCeilingMaterial);
            }
        }

        {
            CDB::MODEL m;
            m.load_geom(rawVerts, static_cast<u32>(verts.size()), rawTris, static_cast<u32>(tris.size()));
            CHECK(m.get_verts_count() == verts.size());
            CHECK(m.get_tris_count() == tris.size());
            for (size_t i = 0; i < verts.size(); ++i)
            {
                CHECK_NEAR(m.get_verts()[i].x, verts[i].x, 0.0);
                CHECK_NEAR(m.get_verts()[i].y, verts[i].y, 0.0);
                CHECK_NEAR(m.get_verts()[i].z, verts[i].z, 0.0);
            }
            for (size_t i = 0; i < tris.size(); ++i)
            {
                CHECK(m.get_tris()[i].verts[0] == tris[i].verts[0]);
                CHECK(m.get_tris()[i].verts[1] == tris[i].verts[1]);
                CHECK(m.get_tris()[i].verts[2] == tris[i].verts[2]);
                CHECK(m.get_tris()[i].dummy == tris[i].dummy);
            }
        }
    }
}
struct TestSpatial final : public SpatialBase
{
    using SpatialBase::SpatialBase;
};

void test_spatial_db_concurrent_readers()
{
    ISpatial_DB db{"test_spatial_db"};
    Fbox bounds;
    bounds.set(V(-128.f, -128.f, -128.f), V(128.f, 128.f, 128.f));
    db.initialize(bounds);

    constexpr u32 kMask = STYPE_COLLIDEABLE | STYPE_RENDERABLE;
    std::vector<std::unique_ptr<TestSpatial>> objects;
    objects.reserve(6 * 6 * 6);
    for (int iz = 0; iz < 6; ++iz)
    {
        for (int iy = 0; iy < 6; ++iy)
        {
            for (int ix = 0; ix < 6; ++ix)
            {
                auto obj = std::make_unique<TestSpatial>(db);
                obj->spatial.type = kMask;
                obj->spatial.sphere.set(V(-50.f + 20.f * ix, -50.f + 20.f * iy, -50.f + 20.f * iz), 2.5f);
                obj->spatial_register();
                objects.push_back(std::move(obj));
            }
        }
    }

    // Build a 6-plane box frustum spanning [-35, 35]^3 (outward normals).
    Fplane planes[6];
    planes[0].build(V(-35.f, 0.f, 0.f), V(-1.f, 0.f, 0.f));
    planes[1].build(V(35.f, 0.f, 0.f), V(1.f, 0.f, 0.f));
    planes[2].build(V(0.f, -35.f, 0.f), V(0.f, -1.f, 0.f));
    planes[3].build(V(0.f, 35.f, 0.f), V(0.f, 1.f, 0.f));
    planes[4].build(V(0.f, 0.f, -35.f), V(0.f, 0.f, -1.f));
    planes[5].build(V(0.f, 0.f, 35.f), V(0.f, 0.f, 1.f));
    CFrustum frustum;
    frustum.CreateFromPlanes(planes, 6);

    const Fvector ray_start = V(-80.f, -10.f, -10.f);
    const Fvector ray_dir = V(1.f, 0.f, 0.f);
    constexpr float ray_range = 160.f;

    const Fvector box_center = V(0.f, 0.f, 0.f);
    const Fvector box_half_extents = V(35.f, 35.f, 35.f);

    xr_vector<ISpatial*> baseline_ray;
    xr_vector<ISpatial*> baseline_ray_nearest;
    xr_vector<ISpatial*> baseline_box;
    xr_vector<ISpatial*> baseline_frustum;

    db.q_ray(baseline_ray, 0, kMask, ray_start, ray_dir, ray_range);
    db.q_ray(baseline_ray_nearest, ISpatial_DB::O_ONLYNEAREST, kMask, ray_start, ray_dir, ray_range);
    db.q_box(baseline_box, 0, kMask, box_center, box_half_extents);
    db.q_frustum(baseline_frustum, 0, kMask, frustum);

    const size_t expected_ray = baseline_ray.size();
    const size_t expected_ray_nearest = baseline_ray_nearest.size();
    const size_t expected_box = baseline_box.size();
    const size_t expected_frustum = baseline_frustum.size();

    CHECK(expected_ray == 6u);
    CHECK(expected_ray_nearest == 1u);
    CHECK(expected_box > 0u);
    CHECK(expected_frustum > 0u);

    constexpr size_t kThreads = 8;
    constexpr size_t kIters = 64;
    std::array<size_t, kThreads> mismatches{};
    std::vector<std::thread> threads;
    threads.reserve(kThreads);

    for (size_t tid = 0; tid < kThreads; ++tid)
    {
        threads.emplace_back(
            [&, tid]()
            {
                xr_vector<ISpatial*> res;
                size_t bad = 0;
                for (size_t i = 0; i < kIters; ++i)
                {
                    db.q_ray(res, 0, kMask, ray_start, ray_dir, ray_range);
                    if (res.size() != expected_ray)
                        ++bad;

                    db.q_ray(res, ISpatial_DB::O_ONLYNEAREST, kMask, ray_start, ray_dir, ray_range);
                    if (res.size() != expected_ray_nearest)
                        ++bad;

                    db.q_box(res, 0, kMask, box_center, box_half_extents);
                    if (res.size() != expected_box)
                        ++bad;

                    db.q_frustum(res, 0, kMask, frustum);
                    if (res.size() != expected_frustum)
                        ++bad;
                }
                mismatches[tid] = bad;
            });
    }

    for (std::thread& t : threads)
        t.join();

    for (size_t tid = 0; tid < kThreads; ++tid)
        CHECK_EQ(mismatches[tid], size_t{0});
}

void test_mt_cdb_build_and_deserialize()
{
    xr_test::TempDir root("cdb_mt");
    CHECK(root.ok());
    if (!root.ok())
        return;

    std::filesystem::create_directories(root.path() / "gamedata");
    std::filesystem::create_directories(root.path() / "appdata" / "logs");
    xr_test::WriteFile(root.path() / "fsgame.ltx", "$arch_dir$ = false| false| $fs_root$\r\n"
                                                   "$game_data$ = true| true| $fs_root$| gamedata\\\r\n"
                                                   "$app_data_root$ = false| false| $fs_root$| appdata\\\r\n"
                                                   "$logs$ = true| false| $app_data_root$| logs\\\r\n");

    const std::string fsgame = (root.path() / "fsgame.ltx").string();
    xray::vfs::RegisterCoreHooks();
    Core.Initialize("cdb_raycast_mt", "-mt_cdb", /*init_fs=*/true, fsgame.c_str());
    CHECK(xr_FS != nullptr);
    CHECK(Core.Params && std::strstr(Core.Params, "-mt_cdb") != nullptr);

    std::vector<Fvector> verts;
    for (u32 j = 0; j <= kGrid; ++j)
        for (u32 i = 0; i <= kGrid; ++i)
            verts.push_back(V(static_cast<float>(i), 0.f, static_cast<float>(j)));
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

    {
        constexpr u32 kCrc = 0x12345678u;
        CDB::MODEL model;
        model.set_model_crc32(kCrc);
        model.build(verts.data(), static_cast<u32>(verts.size()), tris.data(), static_cast<u32>(tris.size()));

        constexpr size_t kReaders = 4;
        std::array<size_t, kReaders> reader_errors{};
        std::vector<std::thread> readers;
        readers.reserve(kReaders);

        for (size_t tid = 0; tid < kReaders; ++tid)
        {
            readers.emplace_back(
                [&, tid]()
                {
                    size_t bad = 0;
                    // Query memory() while CDB-construction may still be in S_BUILD, then syncronize().
                    const size_t early_mem = model.memory();
                    (void)early_mem;
                    model.syncronize();
                    if (model.memory() == 0u)
                        ++bad;

                    CDB::COLLIDER col;
                    col.ray_query(CDB::OPT_CULL | CDB::OPT_ONLYNEAREST, &model, V(2.2f, 5.f, 3.3f), kDown, 50.f);
                    if (col.r_count() != 1u || std::abs(col.r_begin()[0].range - 5.f) > 1e-4f)
                        ++bad;
                    reader_errors[tid] = bad;
                });
        }

        for (std::thread& t : readers)
            t.join();
        for (size_t tid = 0; tid < kReaders; ++tid)
            CHECK_EQ(reader_errors[tid], size_t{0});

        const size_t expected_mem = model.memory();
        CHECK(expected_mem > 0u);

        string_path cache_path{};
        FS.update_path(cache_path, "$app_data_root$", "mt_grid.cform");
        CHECK(model.serialize(cache_path));

        CDB::MODEL loaded;
        loaded.set_model_crc32(kCrc);
        CHECK(loaded.deserialize(cache_path));
        loaded.syncronize();
        CHECK_EQ(loaded.get_verts_count(), model.get_verts_count());
        CHECK_EQ(loaded.get_tris_count(), model.get_tris_count());
        CHECK_EQ(loaded.memory(), expected_mem);

        CDB::COLLIDER col;
        col.ray_query(CDB::OPT_CULL | CDB::OPT_ONLYNEAREST, &loaded, V(2.2f, 5.f, 3.3f), kDown, 50.f);
        CHECK_EQ(col.r_count(), size_t{1});
        if (col.r_count() == 1u)
        {
            CHECK_NEAR(col.r_begin()[0].range, 5.0, 1e-4);
            CHECK_EQ(col.r_begin()[0].id, 2 * (3 * int(kGrid) + 2));
        }
    }

    Core._destroy();
    CHECK(xr_FS == nullptr);
    CHECK(Core.Params == nullptr);
}

void test_thread_local_xrc_isolation(const CDB::MODEL& m)
{
    constexpr size_t kThreads = 4;
    constexpr size_t kIters = 128;
    std::array<const xrXRC*, kThreads> tls_addrs{};
    std::array<size_t, kThreads> mismatches{};
    std::vector<std::thread> threads;
    threads.reserve(kThreads);

    for (size_t tid = 0; tid < kThreads; ++tid)
    {
        threads.emplace_back(
            [&, tid]()
            {
                tls_addrs[tid] = &XRC;
                size_t bad = 0;
                for (size_t iter = 0; iter < kIters; ++iter)
                {
                    if (tid == 0)
                    {
                        XRC.ray_query(0, &m, V(2, 10, 3), kDown, 100.f);
                        std::this_thread::yield();
                        if (XRC.r_count() != 2u)
                            ++bad;
                    }
                    else if (tid == 1)
                    {
                        XRC.ray_query(CDB::OPT_ONLYNEAREST, &m, V(8, 1, 9), kDown, 100.f);
                        std::this_thread::yield();
                        if (XRC.r_count() != 1u || XRC.r_begin()[0].id != 1)
                            ++bad;
                    }
                    else if (tid == 2)
                    {
                        XRC.ray_query(0, &m, V(20, 10, 20), kDown, 100.f);
                        std::this_thread::yield();
                        if (XRC.r_count() != 0u)
                            ++bad;
                    }
                    else
                    {
                        XRC.box_query(0, &m, V(5, 0, 5), V(5, 1, 5));
                        std::this_thread::yield();
                        if (XRC.r_count() != 2u)
                        {
                            ++bad;
                        }
                        else
                        {
                            for (size_t i = 0; i < XRC.r_count(); ++i)
                            {
                                if (XRC.r_begin()[i].material != kFloorMaterial)
                                    ++bad;
                            }
                        }
                    }
                }
                XRC.r_clear_compact();
                mismatches[tid] = bad;
            });
    }

    for (std::thread& t : threads)
        t.join();

    for (size_t i = 0; i < kThreads; ++i)
    {
        CHECK_EQ(mismatches[i], size_t{0});
        CHECK(tls_addrs[i] != nullptr);
        for (size_t j = i + 1; j < kThreads; ++j)
            CHECK(tls_addrs[i] != tls_addrs[j]);
    }
}

std::string build_cform_blob(u32 mat_tag, float z_offset)
{
    constexpr u32 kGridN = 4;
    std::vector<Fvector> verts;
    for (u32 j = 0; j <= kGridN; ++j)
        for (u32 i = 0; i <= kGridN; ++i)
            verts.push_back(V(static_cast<float>(i), z_offset, static_cast<float>(j)));
    const auto at = [](u32 i, u32 j) { return j * (kGridN + 1) + i; };
    std::vector<CDB::TRI> tris;
    for (u32 j = 0; j < kGridN; ++j)
    {
        for (u32 i = 0; i < kGridN; ++i)
        {
            tris.push_back(Tri(at(i, j), at(i, j + 1), at(i + 1, j), mat_tag));
            tris.push_back(Tri(at(i + 1, j + 1), at(i + 1, j), at(i, j + 1), mat_tag));
        }
    }

    hdrCFORM hdr{};
    hdr.version = CFORM_CURRENT_VERSION;
    hdr.vertcount = static_cast<u32>(verts.size());
    hdr.facecount = static_cast<u32>(tris.size());
    hdr.aabb.set(V(0.f, z_offset - 1.f, 0.f),
                 V(static_cast<float>(kGridN), z_offset + 1.f, static_cast<float>(kGridN)));

    CMemoryWriter w;
    w.w(&hdr, sizeof(hdr));
    w.w(verts.data(), static_cast<u32>(verts.size() * sizeof(Fvector)));
    w.w(tris.data(), static_cast<u32>(tris.size() * sizeof(CDB::TRI)));
    return std::string(reinterpret_cast<const char*>(w.pointer()), w.size());
}

void test_memory_budget_tier_and_level_model_cache()
{
    // 1. Memory tier classification (<= 9 GiB -> Low8GiB, > 9 GiB -> Standard16GiBPlus).
    CHECK(ClassifyMemoryBudgetTier(0) == MemoryBudgetTier::Low8GiB);
    CHECK(ClassifyMemoryBudgetTier(8ull * 1024ull * 1024ull * 1024ull) == MemoryBudgetTier::Low8GiB);
    CHECK(ClassifyMemoryBudgetTier(kMemoryBudgetLowTierMaxBytes) == MemoryBudgetTier::Low8GiB);
    CHECK(ClassifyMemoryBudgetTier(kMemoryBudgetLowTierMaxBytes + 1ull) == MemoryBudgetTier::Standard16GiBPlus);
    CHECK(ClassifyMemoryBudgetTier(15ull * 1024ull * 1024ull * 1024ull) == MemoryBudgetTier::Standard16GiBPlus);
    CHECK(QueryPhysicalMemoryBytes() > 0ull);

    xr_test::TempDir root("cdb_level_cache");
    CHECK(root.ok());
    if (!root.ok())
        return;

    std::filesystem::create_directories(root.path() / "gamedata" / "levels" / "zaton");
    std::filesystem::create_directories(root.path() / "gamedata" / "levels" / "jupiter");
    std::filesystem::create_directories(root.path() / "gamedata" / "levels" / "pripyat");
    std::filesystem::create_directories(root.path() / "appdata" / "logs");
    xr_test::WriteFile(root.path() / "fsgame.ltx", "$arch_dir$ = false| false| $fs_root$\r\n"
                                                   "$game_data$ = true| true| $fs_root$| gamedata\\\r\n"
                                                   "$game_levels$ = true| false| $game_data$| levels\\\r\n"
                                                   "$level$ = false| false| $game_levels$| zaton\\\r\n"
                                                   "$app_data_root$ = false| false| $fs_root$| appdata\\\r\n"
                                                   "$logs$ = true| false| $app_data_root$| logs\\\r\n");

    const std::string cform_zaton_v1 = build_cform_blob(1, 0.f);
    const std::string cform_zaton_v2 = build_cform_blob(2, 0.f);
    const std::string cform_jupiter = build_cform_blob(3, 1.f);
    const std::string cform_pripyat = build_cform_blob(4, 2.f);

    const std::string fsgame = (root.path() / "fsgame.ltx").string();
    xray::vfs::RegisterCoreHooks();
    Core.Initialize("cdb_level_cache", "", /*init_fs=*/true, fsgame.c_str());

    auto& cache = CDB::LevelModelCache::Instance();
    cache.Clear();

    static u32 s_materials_crc = 0x11111111u;
    static int s_build_calls = 0;
    auto on_build = [](Fvector*, u32, CDB::TRI*, u32, void*) { ++s_build_calls; };
    auto on_ser = [](IWriter& w) { w.w_u32(s_materials_crc); };
    auto on_deser = [](IReader& r) { return r.r_u32() == s_materials_crc; };

    {
        ISpatial_DB spatial("test_cache_spatial");
        Fbox bounds;
        bounds.set(V(-16.f, -16.f, -16.f), V(16.f, 16.f, 16.f));
        spatial.initialize(bounds);

        // 2. Low8GiB (max_extra_bytes == 0): retains active model across same-level reload,
        //    evicts immediately on cross-level transition.
        cache.SetMaxExtraBytes(0);
        s_build_calls = 0;
        s_materials_crc = 0xAAAAAAAAu;

        auto make_reader = [](std::string& blob)
        { return xr_new<IReader>(static_cast<void*>(blob.data()), blob.size(), 0); };

        std::string buf_zaton_v1 = cform_zaton_v1;
        std::string buf_zaton_v2 = cform_zaton_v2;
        std::string buf_jupiter = cform_jupiter;
        std::string buf_pripyat = cform_pripyat;

        FS.get_path("$level$")->_set("zaton\\");
        const CDB::MODEL* zaton_ptr = nullptr;
        std::weak_ptr<CDB::MODEL> zaton_weak;
        size_t one_model_bytes = 0;
        {
            CObjectSpace os(&spatial);
            os.Load(make_reader(buf_zaton_v1), on_build, on_ser, on_deser, nullptr);
            zaton_ptr = os.GetStaticModel();
            zaton_weak = os.GetStaticModelShared();
            CHECK(zaton_ptr != nullptr);
            CHECK(os.GetStaticTris() == zaton_ptr->get_tris());
            CHECK(os.GetStaticVerts() == zaton_ptr->get_verts());
            CHECK_EQ(s_build_calls, 1);
            one_model_bytes = os.GetStaticModelShared()->memory();
            CHECK(one_model_bytes > 0u);
        }

        // Same-level reload (RAM cache hits first without touching disk or rebuild).
        {
            CObjectSpace os(&spatial);
            os.Load(make_reader(buf_zaton_v1), on_build, on_ser, on_deser, nullptr);
            CHECK_EQ(os.GetStaticModel(), zaton_ptr);
            CHECK_EQ(s_build_calls, 1);
            CHECK_EQ(cache.GetStats().hits, u64{1});
        }

        // Materials CRC invalidation forces miss + rebuild (and Low8GiB evicts previous model).
        s_materials_crc = 0xBBBBBBBBu;
        {
            const auto misses_before = cache.GetStats().misses;
            CObjectSpace os(&spatial);
            os.Load(make_reader(buf_zaton_v1), on_build, on_ser, on_deser, nullptr);
            CHECK(zaton_weak.expired());
            CHECK_EQ(cache.GetStats().misses, misses_before + 1u);
            CHECK_EQ(s_build_calls, 2);
            zaton_weak = os.GetStaticModelShared();
        }

        // CForm CRC invalidation forces miss + rebuild.
        {
            const auto misses_before = cache.GetStats().misses;
            CObjectSpace os(&spatial);
            os.Load(make_reader(buf_zaton_v2), on_build, on_ser, on_deser, nullptr);
            CHECK(zaton_weak.expired());
            CHECK_EQ(cache.GetStats().misses, misses_before + 1u);
            CHECK_EQ(s_build_calls, 3);
        }

        // Low8GiB cross-level unload immediately evicts prior level.
        cache.OnLevelUnload(false);
        CHECK_EQ(cache.GetStats().entry_count, size_t{0});

        // 3. Standard16GiBPlus LRU: allow 2 cached levels (2.5 * one_model_bytes), verify Zaton -> Jupiter -> Zaton
        // hit,
        //    and verify Pripyat evicts oldest non-active entry (Jupiter).
        cache.Clear();
        cache.SetMaxExtraBytes(one_model_bytes * 2u + one_model_bytes / 2u);
        s_build_calls = 0;

        FS.get_path("$level$")->_set("zaton\\");
        const CDB::MODEL* zaton_lru_ptr = nullptr;
        {
            CObjectSpace os(&spatial);
            os.Load(make_reader(buf_zaton_v1), on_build, on_ser, on_deser, nullptr);
            zaton_lru_ptr = os.GetStaticModel();
        }
        cache.OnLevelUnload(false);
        CHECK_EQ(cache.GetStats().entry_count, size_t{1});

        FS.get_path("$level$")->_set("jupiter\\");
        std::weak_ptr<CDB::MODEL> jupiter_weak;
        {
            CObjectSpace os(&spatial);
            os.Load(make_reader(buf_jupiter), on_build, on_ser, on_deser, nullptr);
            jupiter_weak = os.GetStaticModelShared();
        }
        CHECK_EQ(cache.GetStats().entry_count, size_t{2}); // active=jupiter, prior=zaton

        // Transition back to Zaton: hits retained prior-level Zaton without rebuild!
        cache.OnLevelUnload(false);
        FS.get_path("$level$")->_set("zaton\\");
        {
            CObjectSpace os(&spatial);
            os.Load(make_reader(buf_zaton_v1), on_build, on_ser, on_deser, nullptr);
            CHECK_EQ(os.GetStaticModel(), zaton_lru_ptr);
            CHECK_EQ(s_build_calls, 2); // only zaton(1) + jupiter(1), no rebuild on return to zaton
        }

        // Now Zaton is most recently used & active, Jupiter is prior LRU.
        // Tightening extra budget to 1.5x before Pripyat ensures Pripyat keeps Zaton?
        // With 2.5x extra, Pripyat active + (Zaton, Jupiter) <= 2.5x; on unload Pripyat + Zaton = 2x <= 2.5x,
        // or set budget to 1.5 * one_model_bytes while Pripyat loads (active=Pripyat, 1 extra=Zaton -> Jupiter
        // evicted).
        cache.SetMaxExtraBytes(one_model_bytes + one_model_bytes / 2u);
        FS.get_path("$level$")->_set("pripyat\\");
        {
            CObjectSpace os(&spatial);
            os.Load(make_reader(buf_pripyat), on_build, on_ser, on_deser, nullptr);
            CHECK_EQ(s_build_calls, 3);
        }
        CHECK_EQ(cache.GetStats().entry_count, size_t{2});
        CHECK(cache.GetStats().evictions >= u64{1});
        CHECK(jupiter_weak.expired());

        // Verify Jupiter was the one evicted (misses) while Zaton was retained (hits).
        FS.get_path("$level$")->_set("jupiter\\");
        {
            auto miss_before = cache.GetStats().misses;
            CObjectSpace os(&spatial);
            os.Load(make_reader(buf_jupiter), on_build, on_ser, on_deser, nullptr);
            CHECK_EQ(cache.GetStats().misses, miss_before + 1u);
        }

        cache.Clear();
        CHECK_EQ(cache.GetStats().entry_count, size_t{0});
    }

    Core._destroy();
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
        test_grazing_and_axis_aligned_boundary_rays();
        test_multidepth_aabb_traversal_and_options();
        test_unaligned_cform_build_and_load_geom();
        test_spatial_db_concurrent_readers();
        test_thread_local_xrc_isolation(*model);
    }
    Core._destroy();
    test_mt_cdb_build_and_deserialize();
    test_memory_budget_tier_and_level_model_cache();
    return xr_test::finish("cdb_raycast");
}
