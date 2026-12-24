// L0 CTest `math_fbox_pick`: regression coverage for Fbox3::Pick2, Fbox2::Pick2,
// and bitwise float validity helpers without strict-aliasing UB under -O3.

#include "common/xr_test.hpp"

#include "core/xrCore.h"
#include "math/_bitwise.h"
#include "math/_fbox.h"
#include "math/_fbox2.h"

#include <cmath>
#include <limits>

namespace
{
constexpr float kEps = 1e-4f;

Fvector3 V3(float x, float y, float z)
{
    return Fvector3{x, y, z};
}

Fvector2 V2(float x, float y)
{
    return Fvector2{x, y};
}

bool Near(float a, float b)
{
    return std::fabs(a - b) <= kEps;
}

bool NearV3(const Fvector3& a, const Fvector3& b)
{
    return Near(a.x, b.x) && Near(a.y, b.y) && Near(a.z, b.z);
}

bool NearV2(const Fvector2& a, const Fvector2& b)
{
    return Near(a.x, b.x) && Near(a.y, b.y);
}

[[gnu::noinline]] Fbox3::ERP_Result PickBox3(Fbox3& box, const Fvector3& origin, const Fvector3& dir, Fvector3& coord)
{
    return box.Pick2(origin, dir, coord);
}

[[gnu::noinline]] BOOL PickBox2(Fbox2& box, const Fvector2& origin, const Fvector2& dir, Fvector2& coord)
{
    return box.Pick2(origin, dir, coord);
}

[[gnu::noinline]] bool CheckGremlin(float v)
{
    return fis_gremlin(v);
}

[[gnu::noinline]] bool CheckDenormal(float v)
{
    return fis_denormal(v);
}

void test_fbox3_pick2()
{
    Fbox3 door_slab;
    door_slab.set(V3(-0.5f, -1.0f, -0.1f), V3(0.5f, 1.0f, 0.1f));

    Fvector3 coord{};

    // Axis-aligned hits from all 6 directions, starting with exact Skadovsk door -Z case.
    CHECK_EQ(PickBox3(door_slab, V3(0.0f, 0.0f, 2.0f), V3(0.0f, 0.0f, -1.0f), coord), Fbox3::rpOriginOutside);
    CHECK(NearV3(coord, V3(0.0f, 0.0f, 0.1f)));

    CHECK_EQ(PickBox3(door_slab, V3(0.0f, 0.0f, -2.0f), V3(0.0f, 0.0f, 1.0f), coord), Fbox3::rpOriginOutside);
    CHECK(NearV3(coord, V3(0.0f, 0.0f, -0.1f)));

    CHECK_EQ(PickBox3(door_slab, V3(2.0f, 0.0f, 0.0f), V3(-1.0f, 0.0f, 0.0f), coord), Fbox3::rpOriginOutside);
    CHECK(NearV3(coord, V3(0.5f, 0.0f, 0.0f)));

    CHECK_EQ(PickBox3(door_slab, V3(-2.0f, 0.0f, 0.0f), V3(1.0f, 0.0f, 0.0f), coord), Fbox3::rpOriginOutside);
    CHECK(NearV3(coord, V3(-0.5f, 0.0f, 0.0f)));

    CHECK_EQ(PickBox3(door_slab, V3(0.0f, 3.0f, 0.0f), V3(0.0f, -1.0f, 0.0f), coord), Fbox3::rpOriginOutside);
    CHECK(NearV3(coord, V3(0.0f, 1.0f, 0.0f)));

    CHECK_EQ(PickBox3(door_slab, V3(0.0f, -3.0f, 0.0f), V3(0.0f, 1.0f, 0.0f), coord), Fbox3::rpOriginOutside);
    CHECK(NearV3(coord, V3(0.0f, -1.0f, 0.0f)));

    // Diagonal hit entering +Z face at (0.1, 0.05, 0.1).
    Fvector3 diag_origin = V3(1.1f, 0.55f, 1.1f);
    Fvector3 diag_dir;
    diag_dir.sub(V3(0.1f, 0.05f, 0.1f), diag_origin).normalize();
    CHECK_EQ(PickBox3(door_slab, diag_origin, diag_dir, coord), Fbox3::rpOriginOutside);
    CHECK(NearV3(coord, V3(0.1f, 0.05f, 0.1f)));

    // Origin inside box.
    CHECK_EQ(PickBox3(door_slab, V3(0.0f, 0.0f, 0.0f), V3(0.0f, 0.0f, -1.0f), coord), Fbox3::rpOriginInside);
    CHECK(NearV3(coord, V3(0.0f, 0.0f, 0.0f)));

    // Misses: pointing away, passing beside, parallel outside with exact zero components.
    CHECK_EQ(PickBox3(door_slab, V3(0.0f, 0.0f, 2.0f), V3(0.0f, 0.0f, 1.0f), coord), Fbox3::rpNone);
    CHECK_EQ(PickBox3(door_slab, V3(1.0f, 0.0f, 2.0f), V3(0.0f, 0.0f, -1.0f), coord), Fbox3::rpNone);
    CHECK_EQ(PickBox3(door_slab, V3(1.0f, 0.0f, 0.0f), V3(0.0f, 1.0f, 0.0f), coord), Fbox3::rpNone);
}

void test_fbox2_pick2()
{
    Fbox2 box;
    box.set(-0.5f, -1.0f, 0.5f, 1.0f);

    Fvector2 coord{};

    CHECK(PickBox2(box, V2(2.0f, 0.0f), V2(-1.0f, 0.0f), coord));
    CHECK(NearV2(coord, V2(0.5f, 0.0f)));

    CHECK(PickBox2(box, V2(-2.0f, 0.0f), V2(1.0f, 0.0f), coord));
    CHECK(NearV2(coord, V2(-0.5f, 0.0f)));

    CHECK(PickBox2(box, V2(0.0f, 2.0f), V2(0.0f, -1.0f), coord));
    CHECK(NearV2(coord, V2(0.0f, 1.0f)));

    CHECK(PickBox2(box, V2(0.0f, -2.0f), V2(0.0f, 1.0f), coord));
    CHECK(NearV2(coord, V2(0.0f, -1.0f)));

    Fvector2 diag_dir;
    diag_dir.sub(V2(0.0f, 0.0f), V2(1.5f, 2.0f)).normalize();
    CHECK(PickBox2(box, V2(1.5f, 2.0f), diag_dir, coord));

    CHECK(PickBox2(box, V2(0.0f, 0.0f), V2(1.0f, 0.0f), coord));
    CHECK(NearV2(coord, V2(0.0f, 0.0f)));

    CHECK(!PickBox2(box, V2(2.0f, 0.0f), V2(1.0f, 0.0f), coord));
    CHECK(!PickBox2(box, V2(2.0f, 1.5f), V2(-1.0f, 0.0f), coord));
    CHECK(!PickBox2(box, V2(1.0f, 0.0f), V2(0.0f, 1.0f), coord));
}

void test_bitwise_float_checks()
{
    CHECK(!CheckDenormal(1.0f));
    CHECK(!CheckDenormal(-1.0f));
    CHECK(CheckDenormal(0.0f));
    CHECK(CheckDenormal(-0.0f));
    CHECK(CheckDenormal(1e-40f));

    CHECK(!CheckGremlin(1.0f));
    CHECK(!CheckGremlin(-1.0f));
    CHECK(CheckGremlin(std::numeric_limits<float>::quiet_NaN()));
    CHECK(CheckGremlin(std::numeric_limits<float>::infinity()));
    CHECK(CheckGremlin(-std::numeric_limits<float>::infinity()));
}
} // namespace

int main()
{
    test_fbox3_pick2();
    test_fbox2_pick2();
    test_bitwise_float_checks();
    return ::xr_test::finish("math_fbox_pick");
}
