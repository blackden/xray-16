// Differential Oracle Probe (M5.0 S3 #73)
// Deterministic probe exercising Fbox3/Fbox2::Pick2, CDB::MODEL/COLLIDER ray_query,
// Common/LevelStructure.hpp packed nodes in unaligned buffers, and ODE rigid-body physics
// across Debug (-O0) and Release (-O3) builds. Emits JSON on stdout.

#include "core/xrCore.h"
#include "math/_fbox.h"
#include "math/_fbox2.h"
#include "cdb/xrCDB.h"
#include "vfs/xr_ini.h"
#include "Common/LevelStructure.hpp"

#include <ode/ode.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <new>
#include <random>
#include <string>
#include <vector>

// Friends declared in Common/LevelStructure.hpp for private packed link/pos setters.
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
constexpr u32 kDefaultSeed = 0x58524159u;
constexpr int kFbox3Count = 500;
constexpr int kFbox2Count = 500;
constexpr int kCdbCount = 500;
constexpr int kLevelStructCount = 256;
constexpr int kOdeSteps = 200;

struct ProbeCase
{
    std::string id;
    std::vector<int64_t> ints;
    std::vector<double> floats;
};

const char* GetArchName() noexcept
{
#if defined(XR_ARCHITECTURE_X64)
    return "x86_64";
#elif defined(XR_ARCHITECTURE_ARM64)
    return "arm64";
#else
    return "unknown";
#endif
}

bool ParseU32(const char* s, u32& out) noexcept
{
    if (!s || s[0] == '\0' || s[0] == '-')
        return false;
    char* end = nullptr;
    const unsigned long val = std::strtoul(s, &end, 0);
    if (!end || *end != '\0' || val > std::numeric_limits<u32>::max())
        return false;
    out = static_cast<u32>(val);
    return true;
}

bool ParseArgs(int argc, char** argv, u32& seed) noexcept
{
    for (int i = 1; i < argc; ++i)
    {
        const std::string arg = argv[i];
        if (arg == "--seed")
        {
            if (i + 1 >= argc || !ParseU32(argv[i + 1], seed))
                return false;
            ++i;
        }
        else if (arg.rfind("--seed=", 0) == 0)
        {
            if (!ParseU32(arg.c_str() + 7, seed))
                return false;
        }
        else
        {
            return false;
        }
    }
    return true;
}

float UniformFloat(std::mt19937& rng, float lo, float hi) noexcept
{
    const double unit = static_cast<double>(rng()) / 4294967296.0;
    return static_cast<float>(lo + unit * (hi - lo));
}

double SanitizeFloat(float v) noexcept
{
    const double d = static_cast<double>(v);
    if (!std::isfinite(d))
        return 0.0;
    if (d == 0.0)
        return 0.0; // Normalize -0.0 -> 0.0
    return d;
}

void RunFboxProbe(std::mt19937& rng, std::vector<ProbeCase>& out)
{
    struct Fixed3
    {
        Fbox3 box;
        Fvector3 origin;
        Fvector3 dir;
    };
    const std::array<Fixed3, 12> fixed3 = {{
        // Skadovsk door -Z / +Z / +-X / +-Y
        {Fbox3().set(-0.5f, -1.0f, -0.1f, 0.5f, 1.0f, 0.1f), {0.0f, 0.0f, 2.0f}, {0.0f, 0.0f, -1.0f}},
        {Fbox3().set(-0.5f, -1.0f, -0.1f, 0.5f, 1.0f, 0.1f), {0.0f, 0.0f, -2.0f}, {0.0f, 0.0f, 1.0f}},
        {Fbox3().set(-0.5f, -1.0f, -0.1f, 0.5f, 1.0f, 0.1f), {2.0f, 0.0f, 0.0f}, {-1.0f, 0.0f, 0.0f}},
        {Fbox3().set(-0.5f, -1.0f, -0.1f, 0.5f, 1.0f, 0.1f), {-2.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}},
        {Fbox3().set(-0.5f, -1.0f, -0.1f, 0.5f, 1.0f, 0.1f), {0.0f, 3.0f, 0.0f}, {0.0f, -1.0f, 0.0f}},
        {Fbox3().set(-0.5f, -1.0f, -0.1f, 0.5f, 1.0f, 0.1f), {0.0f, -3.0f, 0.0f}, {0.0f, 1.0f, 0.0f}},
        // Origin inside
        {Fbox3().set(-1.0f, -1.0f, -1.0f, 1.0f, 1.0f, 1.0f), {0.2f, -0.3f, 0.4f}, {0.0f, 0.0f, -1.0f}},
        // Corner grazing
        {Fbox3().set(0.0f, 0.0f, 0.0f, 2.0f, 2.0f, 2.0f), {-1.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}},
        // Negative zero components in direction
        {Fbox3().set(-1.0f, -1.0f, -1.0f, 1.0f, 1.0f, 1.0f), {0.0f, 0.0f, 3.0f}, {-0.0f, -0.0f, -1.0f}},
        // Pointing away
        {Fbox3().set(-1.0f, -1.0f, -1.0f, 1.0f, 1.0f, 1.0f), {0.0f, 0.0f, 3.0f}, {0.0f, 0.0f, 1.0f}},
        // Parallel outside
        {Fbox3().set(-1.0f, -1.0f, -1.0f, 1.0f, 1.0f, 1.0f), {2.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}},
        // Diagonal miss
        {Fbox3().set(-1.0f, -1.0f, -1.0f, 1.0f, 1.0f, 1.0f), {3.0f, 3.0f, 3.0f}, {-1.0f, 0.2f, 0.1f}},
    }};

    for (int idx = 0; idx < kFbox3Count; ++idx)
    {
        Fbox3 box;
        Fvector3 origin{};
        Fvector3 dir{};
        if (idx < static_cast<int>(fixed3.size()))
        {
            box = fixed3[idx].box;
            origin = fixed3[idx].origin;
            dir = fixed3[idx].dir;
            dir.normalize();
        }
        else
        {
            const float cx = UniformFloat(rng, -5.0f, 5.0f);
            const float cy = UniformFloat(rng, -5.0f, 5.0f);
            const float cz = UniformFloat(rng, -5.0f, 5.0f);
            const float hx = UniformFloat(rng, 0.2f, 3.0f);
            const float hy = UniformFloat(rng, 0.2f, 3.0f);
            const float hz = UniformFloat(rng, 0.2f, 3.0f);
            box.set(cx - hx, cy - hy, cz - hz, cx + hx, cy + hy, cz + hz);

            origin.set(UniformFloat(rng, -8.0f, 8.0f), UniformFloat(rng, -8.0f, 8.0f), UniformFloat(rng, -8.0f, 8.0f));
            if (idx % 5 == 0)
            {
                // Axis-aligned directions with exact zeros
                const int axis = idx % 3;
                const float sign = (idx % 2 == 0) ? 1.0f : -1.0f;
                dir.set(axis == 0 ? sign : 0.0f, axis == 1 ? sign : 0.0f, axis == 2 ? sign : 0.0f);
            }
            else
            {
                dir.set(cx - origin.x + UniformFloat(rng, -2.5f, 2.5f), cy - origin.y + UniformFloat(rng, -2.5f, 2.5f),
                        cz - origin.z + UniformFloat(rng, -2.5f, 2.5f));
                if (dir.square_magnitude() < 1e-4f)
                    dir.set(0.0f, 0.0f, 1.0f);
                dir.normalize();
            }
        }

        Fvector3 coord{};
        const Fbox3::ERP_Result res = box.Pick2(origin, dir, coord);
        if (res == Fbox3::rpNone)
            coord.set(0.0f, 0.0f, 0.0f);

        ProbeCase c;
        c.id = "fbox:" + std::to_string(idx);
        c.ints.push_back(static_cast<int64_t>(res));
        c.floats.push_back(SanitizeFloat(coord.x));
        c.floats.push_back(SanitizeFloat(coord.y));
        c.floats.push_back(SanitizeFloat(coord.z));
        out.push_back(std::move(c));
    }

    struct Fixed2
    {
        Fbox2 box;
        Fvector2 origin;
        Fvector2 dir;
    };
    const std::array<Fixed2, 8> fixed2 = {{
        {Fbox2().set(-0.5f, -1.0f, 0.5f, 1.0f), {2.0f, 0.0f}, {-1.0f, 0.0f}},
        {Fbox2().set(-0.5f, -1.0f, 0.5f, 1.0f), {-2.0f, 0.0f}, {1.0f, 0.0f}},
        {Fbox2().set(-0.5f, -1.0f, 0.5f, 1.0f), {0.0f, 2.0f}, {0.0f, -1.0f}},
        {Fbox2().set(-0.5f, -1.0f, 0.5f, 1.0f), {0.0f, -2.0f}, {0.0f, 1.0f}},
        {Fbox2().set(-0.5f, -1.0f, 0.5f, 1.0f), {0.0f, 0.0f}, {1.0f, 0.0f}},
        {Fbox2().set(-0.5f, -1.0f, 0.5f, 1.0f), {2.0f, 0.0f}, {1.0f, 0.0f}},
        {Fbox2().set(-0.5f, -1.0f, 0.5f, 1.0f), {2.0f, 1.5f}, {-1.0f, 0.0f}},
        {Fbox2().set(-0.5f, -1.0f, 0.5f, 1.0f), {1.0f, 0.0f}, {-0.0f, 1.0f}},
    }};

    for (int idx = 0; idx < kFbox2Count; ++idx)
    {
        Fbox2 box;
        Fvector2 origin{};
        Fvector2 dir{};
        if (idx < static_cast<int>(fixed2.size()))
        {
            box = fixed2[idx].box;
            origin = fixed2[idx].origin;
            dir = fixed2[idx].dir;
            dir.normalize();
        }
        else
        {
            const float cx = UniformFloat(rng, -5.0f, 5.0f);
            const float cy = UniformFloat(rng, -5.0f, 5.0f);
            const float hx = UniformFloat(rng, 0.2f, 3.0f);
            const float hy = UniformFloat(rng, 0.2f, 3.0f);
            box.set(cx - hx, cy - hy, cx + hx, cy + hy);
            origin.set(UniformFloat(rng, -8.0f, 8.0f), UniformFloat(rng, -8.0f, 8.0f));
            if (idx % 4 == 0)
            {
                const float sign = (idx % 2 == 0) ? 1.0f : -1.0f;
                dir.set((idx % 8 == 0) ? sign : 0.0f, (idx % 8 != 0) ? sign : 0.0f);
            }
            else
            {
                dir.set(cx - origin.x + UniformFloat(rng, -2.5f, 2.5f), cy - origin.y + UniformFloat(rng, -2.5f, 2.5f));
                if (dir.square_magnitude() < 1e-4f)
                    dir.set(1.0f, 0.0f);
                dir.normalize();
            }
        }

        Fvector2 coord{};
        const BOOL res = box.Pick2(origin, dir, coord);
        if (!res)
            coord.set(0.0f, 0.0f);

        ProbeCase c;
        c.id = "fbox:" + std::to_string(kFbox3Count + idx);
        c.ints.push_back(res ? 1 : 0);
        c.floats.push_back(SanitizeFloat(coord.x));
        c.floats.push_back(SanitizeFloat(coord.y));
        c.floats.push_back(0.0);
        out.push_back(std::move(c));
    }
}

void AppendCdbBox(std::vector<Fvector>& verts, std::vector<CDB::TRI>& tris, float x0, float y0, float z0, float x1,
                  float y1, float z1, u32 material)
{
    const u32 b = static_cast<u32>(verts.size());
    verts.push_back(Fvector{x0, y0, z0});
    verts.push_back(Fvector{x1, y0, z0});
    verts.push_back(Fvector{x0, y1, z0});
    verts.push_back(Fvector{x1, y1, z0});
    verts.push_back(Fvector{x0, y0, z1});
    verts.push_back(Fvector{x1, y0, z1});
    verts.push_back(Fvector{x0, y1, z1});
    verts.push_back(Fvector{x1, y1, z1});

    const u32 idx[12][3] = {
        {0, 4, 2}, {6, 2, 4}, {1, 3, 5}, {7, 5, 3}, {0, 1, 4}, {5, 4, 1},
        {2, 6, 3}, {7, 3, 6}, {0, 2, 1}, {3, 1, 2}, {4, 5, 6}, {7, 6, 5},
    };
    for (const auto& t : idx)
    {
        CDB::TRI tri{};
        tri.verts[0] = b + t[0];
        tri.verts[1] = b + t[1];
        tri.verts[2] = b + t[2];
        tri.material = material;
        tris.push_back(tri);
    }
}

void RunCdbProbe(std::mt19937& rng, std::vector<ProbeCase>& out)
{
    constexpr u32 kGrid = 8;
    std::vector<Fvector> verts;
    std::vector<CDB::TRI> tris;

    for (u32 j = 0; j <= kGrid; ++j)
    {
        for (u32 i = 0; i <= kGrid; ++i)
        {
            const float x = static_cast<float>(i) * 2.0f;
            const float z = static_cast<float>(j) * 2.0f;
            const float y = UniformFloat(rng, -0.5f, 0.5f);
            verts.push_back(Fvector{x, y, z});
        }
    }
    const auto at = [](u32 i, u32 j) { return j * (kGrid + 1) + i; };
    for (u32 j = 0; j < kGrid; ++j)
    {
        for (u32 i = 0; i < kGrid; ++i)
        {
            const u32 mat = (j * kGrid + i) % 16u;
            CDB::TRI t0{};
            t0.verts[0] = at(i, j);
            t0.verts[1] = at(i, j + 1);
            t0.verts[2] = at(i + 1, j);
            t0.material = mat;
            tris.push_back(t0);

            CDB::TRI t1{};
            t1.verts[0] = at(i + 1, j + 1);
            t1.verts[1] = at(i + 1, j);
            t1.verts[2] = at(i, j + 1);
            t1.material = mat;
            tris.push_back(t1);
        }
    }

    AppendCdbBox(verts, tris, 2.0f, 1.0f, 2.0f, 6.0f, 4.0f, 6.0f, 21u);
    AppendCdbBox(verts, tris, 8.0f, 2.0f, 8.0f, 14.0f, 6.0f, 12.0f, 22u);
    AppendCdbBox(verts, tris, 4.0f, -3.0f, 10.0f, 10.0f, -1.0f, 14.0f, 23u);

    CDB::MODEL model;
    model.build(verts.data(), static_cast<u32>(verts.size()), tris.data(), static_cast<u32>(tris.size()));

    const std::array<u32, 4> modes = {
        0u,
        u32{CDB::OPT_CULL},
        u32{CDB::OPT_ONLYNEAREST},
        u32{CDB::OPT_CULL | CDB::OPT_ONLYNEAREST},
    };

    CDB::COLLIDER collider;
    for (int idx = 0; idx < kCdbCount; ++idx)
    {
        const u32 mode = modes[idx % modes.size()];
        Fvector origin{};
        Fvector dir{};
        if (idx < 16)
        {
            // Grazing and axis-aligned boundary cases
            origin.set((idx % 4) * 2.0f, (idx % 2 == 0) ? 10.0f : -6.0f, (idx / 4) * 2.0f + 0.5f);
            dir.set(0.0f, (idx % 2 == 0) ? -1.0f : 1.0f, 0.0f);
        }
        else
        {
            origin.set(UniformFloat(rng, -2.0f, 18.0f), UniformFloat(rng, -6.0f, 12.0f),
                       UniformFloat(rng, -2.0f, 18.0f));
            const Fvector target{UniformFloat(rng, 1.0f, 15.0f), UniformFloat(rng, -2.0f, 5.0f),
                                 UniformFloat(rng, 1.0f, 15.0f)};
            dir.sub(target, origin);
            if (dir.square_magnitude() < 1e-4f)
                dir.set(0.0f, -1.0f, 0.0f);
            dir.normalize();
        }

        collider.ray_query(mode, &model, origin, dir, 100.0f);
        const auto count = static_cast<int64_t>(collider.r_count());

        ProbeCase c;
        c.id = "cdb:" + std::to_string(idx);
        if (count > 0)
        {
            const CDB::RESULT* begin = collider.r_begin();
            const CDB::RESULT* end = begin + collider.r_count();
            const CDB::RESULT* best = std::min_element(begin, end,
                                                       [](const CDB::RESULT& a, const CDB::RESULT& b)
                                                       {
                                                           if (a.range != b.range)
                                                               return a.range < b.range;
                                                           return a.id < b.id;
                                                       });
            c.ints = {count, static_cast<int64_t>(best->id), static_cast<int64_t>(best->material)};
            c.floats = {SanitizeFloat(best->range), SanitizeFloat(best->u), SanitizeFloat(best->v)};
        }
        else
        {
            c.ints = {0, -1, 0};
            c.floats = {0.0, 0.0, 0.0};
        }
        out.push_back(std::move(c));
    }
}

void RunLevelStructureProbe(std::mt19937& rng, std::vector<ProbeCase>& out)
{
    for (int idx = 0; idx < kLevelStructCount; ++idx)
    {
        alignas(8) std::array<u8, 64> buf10{};
        alignas(8) std::array<u8, 64> buf7{};
        alignas(8) std::array<u8, 64> buf13{};
        alignas(8) std::array<u8, 64> buf13_direct{};
        buf10.fill(0);
        buf7.fill(0);
        buf13.fill(0);
        buf13_direct.fill(0);

        const size_t off0 = static_cast<size_t>(idx) % 4;
        const size_t off1 = static_cast<size_t>(idx + 1) % 4;
        const size_t off2 = static_cast<size_t>(idx + 2) % 4;
        const size_t off3 = static_cast<size_t>(idx + 3) % 4;

        auto* n10 = ::new (buf10.data() + off0) NodeCompressed10{};
        auto* n7 = ::new (buf7.data() + off1) NodeCompressed7{};
        auto* n13 = ::new (buf13.data() + off2) NodeCompressed13{};
        auto* n13d = ::new (buf13_direct.data() + off3) NodeCompressed13{};

        const std::array<u32, 4> links23 = {
            static_cast<u32>(rng() & NodeCompressed10::LINK_MASK),
            static_cast<u32>(rng() & NodeCompressed10::LINK_MASK),
            static_cast<u32>(rng() & NodeCompressed10::LINK_MASK),
            static_cast<u32>(rng() & NodeCompressed10::LINK_MASK),
        };
        const std::array<u32, 4> links26 = {
            static_cast<u32>(rng() & NodeCompressed13::LINK_MASK),
            static_cast<u32>(rng() & NodeCompressed13::LINK_MASK),
            static_cast<u32>(rng() & NodeCompressed13::LINK_MASK),
            static_cast<u32>(rng() & NodeCompressed13::LINK_MASK),
        };
        const u32 xz = static_cast<u32>(rng() & NodePosition4::MAX_XZ);
        const u16 y = static_cast<u16>(rng() & NodePosition4::MAX_Y);

        for (u8 l = 0; l < 4; ++l)
            CNodeCompressed::set_link(*n10, l, links23[l]);
        CNodePositionConverter::set(n10->p, xz, y);
        n10->high.cover0 = static_cast<u16>(idx & 0xFu);
        n10->plane = static_cast<u16>(idx * 17u);

        std::memcpy(n7->data, n10->data, sizeof(n7->data));
        n7->cover = n10->high;
        n7->plane = n10->plane;
        CNodePositionConverter::set(n7->p, n10->p.xz(), static_cast<u16>(n10->p.y()));
        *n13 = *n7;

        for (u8 l = 0; l < 4; ++l)
            CNodeCompressed::set_link(*n13d, l, links26[l]);
        n13d->plane = static_cast<u16>(idx * 31u);
        n13d->high.cover1 = static_cast<u16>((idx + 3) & 0xFu);

        ProbeCase c;
        c.id = "level_structure:" + std::to_string(idx);
        if (idx % 2 == 0)
        {
            c.ints = {
                static_cast<int64_t>(n13d->link(0)), static_cast<int64_t>(n13d->link(1)),
                static_cast<int64_t>(n13d->link(2)), static_cast<int64_t>(n13d->link(3)),
                static_cast<int64_t>(n10->p.xz()),   static_cast<int64_t>(n10->p.y()),
            };
        }
        else
        {
            c.ints = {
                static_cast<int64_t>(n13->link(0)), static_cast<int64_t>(n13->link(1)),
                static_cast<int64_t>(n13->link(2)), static_cast<int64_t>(n13->link(3)),
                static_cast<int64_t>(n13->p.xz()),  static_cast<int64_t>(n13->p.y()),
            };
        }
        out.push_back(std::move(c));
    }
}

struct OdeCollideCtx
{
    dWorldID world{};
    std::vector<dJointID> step_joints;
    int contacts{};
};

void OdeNearCallback(void* data, dGeomID o1, dGeomID o2)
{
    auto* ctx = static_cast<OdeCollideCtx*>(data);
    dBodyID b1 = dGeomGetBody(o1);
    dBodyID b2 = dGeomGetBody(o2);
    if (!b1 && !b2)
        return;

    constexpr int kMaxContacts = 8;
    dContactGeom geoms[kMaxContacts]{};
    const int n = dCollide(o1, o2, kMaxContacts, geoms, sizeof(dContactGeom));
    for (int i = 0; i < n; ++i)
    {
        dContact contact{};
        contact.surface.mode = dContactBounce;
        contact.surface.mu = 0.5f;
        contact.surface.bounce = 0.4f;
        contact.surface.bounce_vel = 0.1f;
        contact.geom = geoms[i];
        dJointID j = dJointCreateContact(ctx->world, nullptr, &contact);
        dJointAttach(j, b1, b2);
        ctx->step_joints.push_back(j);
        ++ctx->contacts;
    }
}

void RunOdeProbe(std::mt19937& rng, std::vector<ProbeCase>& out)
{
    dWorldID world = dWorldCreate();
    dWorldSetGravity(world, 0.0f, -9.81f, 0.0f);
    dWorldSetERP(world, 0.2f);
    dWorldSetCFM(world, 1e-5f);

    dSpaceID space = dSimpleSpaceCreate(0);
    dCreatePlane(space, 0.0f, 1.0f, 0.0f, 0.0f);

    const float vx0 = 1.2f + UniformFloat(rng, -0.15f, 0.15f);
    const float vz0 = -0.4f + UniformFloat(rng, -0.15f, 0.15f);
    const float vx1 = -0.8f + UniformFloat(rng, -0.15f, 0.15f);
    const float vz1 = 0.6f + UniformFloat(rng, -0.15f, 0.15f);

    dBodyID b0 = dBodyCreate(world);
    dMass m0;
    dMassSetSphereTotal(&m0, 1.0f, 0.5f);
    dBodySetMass(b0, &m0);
    dBodySetPosition(b0, 0.0f, 2.0f, 0.0f);
    dBodySetLinearVel(b0, vx0, 0.5f, vz0);
    dGeomID g0 = dCreateSphere(space, 0.5f);
    dGeomSetBody(g0, b0);

    dBodyID b1 = dBodyCreate(world);
    dMass m1;
    dMassSetSphereTotal(&m1, 1.5f, 0.4f);
    dBodySetMass(b1, &m1);
    dBodySetPosition(b1, 0.35f, 3.2f, 0.1f);
    dBodySetLinearVel(b1, vx1, 0.0f, vz1);
    dGeomID g1 = dCreateSphere(space, 0.4f);
    dGeomSetBody(g1, b1);

    OdeCollideCtx ctx{world, {}, 0};
    ctx.step_joints.reserve(16);

    for (int step = 0; step < kOdeSteps; ++step)
    {
        ctx.contacts = 0;
        dSpaceCollide(space, &ctx, &OdeNearCallback);
        dWorldStep(world, 0.01f);
        for (dJointID j : ctx.step_joints)
            dJointDestroy(j);
        ctx.step_joints.clear();

        const dReal* pos0 = dBodyGetPosition(b0);
        const dReal* vel0 = dBodyGetLinearVel(b0);
        const dReal* pos1 = dBodyGetPosition(b1);

        ProbeCase c;
        c.id = "ode:" + std::to_string(step);
        c.ints = {static_cast<int64_t>(step), static_cast<int64_t>(ctx.contacts)};
        c.floats = {
            SanitizeFloat(pos0[0]), SanitizeFloat(pos0[1]), SanitizeFloat(pos0[2]),
            SanitizeFloat(vel0[0]), SanitizeFloat(vel0[1]), SanitizeFloat(vel0[2]),
            SanitizeFloat(pos1[0]), SanitizeFloat(pos1[1]), SanitizeFloat(pos1[2]),
        };
        out.push_back(std::move(c));
    }

    dSpaceDestroy(space);
    dWorldDestroy(world);
    dCloseODE();
}

u32 HashInt64Le(u32 crc, int64_t val) noexcept
{
    uint64_t u = static_cast<uint64_t>(val);
    std::array<u8, 8> bytes{};
    for (size_t i = 0; i < 8; ++i)
        bytes[i] = static_cast<u8>((u >> (i * 8)) & 0xFFu);
    return crc32(bytes.data(), static_cast<u32>(bytes.size()), crc);
}

u32 ComputeDiagnosticCrc32(const std::vector<ProbeCase>& cases) noexcept
{
    u32 crc = 0;
    for (const auto& c : cases)
    {
        for (int64_t iv : c.ints)
            crc = HashInt64Le(crc, iv);
        for (double fv : c.floats)
        {
            const int64_t q = std::isfinite(fv) ? static_cast<int64_t>(std::llround(fv * 10000.0)) : 0;
            crc = HashInt64Le(crc, q);
        }
    }
    return crc;
}

void EmitJson(u32 seed, u32 diag_crc, const std::vector<ProbeCase>& cases)
{
    std::string out;
    out.reserve(cases.size() * 96 + 256);

    char hdr[512];
    std::snprintf(hdr, sizeof(hdr),
                  "{\"version\":1,\"seed\":%u,\"build_config\":\"%s\",\"arch\":\"%s\","
                  "\"counts\":{\"fbox\":%d,\"cdb\":%d,\"level_structure\":%d,\"ode\":%d},"
                  "\"crc32\":\"0x%08x\",\"cases\":[",
                  seed, _XRAY_CONFIGURATION_MARKER, GetArchName(), kFbox3Count + kFbox2Count, kCdbCount,
                  kLevelStructCount, kOdeSteps, diag_crc);
    out += hdr;

    char num[64];
    for (size_t ci = 0; ci < cases.size(); ++ci)
    {
        if (ci > 0)
            out += ',';
        const auto& c = cases[ci];
        out += "{\"id\":\"";
        out += c.id;
        out += "\",\"i\":[";
        for (size_t ii = 0; ii < c.ints.size(); ++ii)
        {
            if (ii > 0)
                out += ',';
            std::snprintf(num, sizeof(num), "%lld", static_cast<long long>(c.ints[ii]));
            out += num;
        }
        out += "],\"f\":[";
        for (size_t fi = 0; fi < c.floats.size(); ++fi)
        {
            if (fi > 0)
                out += ',';
            std::snprintf(num, sizeof(num), "%.9g", c.floats[fi]);
            out += num;
        }
        out += "]}";
    }
    out += "]}\n";
    std::fwrite(out.data(), 1, out.size(), stdout);
    std::fflush(stdout);
}
} // namespace

int main(int argc, char** argv)
{
    u32 seed = kDefaultSeed;
    if (!ParseArgs(argc, argv, seed))
    {
        std::fprintf(stderr, "usage: differential_oracle_probe [--seed <u32>]\n");
        return 2;
    }

    Core.Initialize("oracle", "", /*init_fs=*/false);

    std::mt19937 rng(seed);
    std::vector<ProbeCase> cases;
    cases.reserve(kFbox3Count + kFbox2Count + kCdbCount + kLevelStructCount + kOdeSteps);

    RunFboxProbe(rng, cases);
    RunCdbProbe(rng, cases);
    RunLevelStructureProbe(rng, cases);
    RunOdeProbe(rng, cases);

    const u32 diag_crc = ComputeDiagnosticCrc32(cases);
    EmitJson(seed, diag_crc, cases);

    Core._destroy();
    return 0;
}
