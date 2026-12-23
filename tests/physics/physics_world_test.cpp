// L2 `physics` (M3.5 #37): the physics service against a fake engine host — no xrEngine, render,
// sound or game data.
//
// Covers: IPhysics host install/remove, world create/destroy through the service and the legacy
// free functions, frame listener registration with the host (main / mt sequence), the world
// stepping on host-driven frames with the host clock, gravity, statistics, re-creating a world,
// PhysicsNetState / PhysicsBonesNetState (de)serialization through NET_Packet (exact and
// quantized), and the HitType values physics shares with L4.

#include "common/xr_test.hpp"

#include "core/xrCore.h"
#include "core/net_utils.h"
#include "cdb/ISpatial.h"
#include "cdb/xr_area.h"

#include "physics/HitType.hpp"
#include "physics/IPhysics.hpp"
#include "physics/PhysicsNetState.hpp"
#include "xrPhysics/IPHWorld.h"

#include <cmath>
#include <cstdlib>

namespace
{
using namespace xray::physics;

class FakeHost final : public IPhysicsWorldHost
{
public:
    float frame_delta{0.1f};
    u32 time_ms{1000};
    IPhysicsFrameListener* listener{};
    bool listener_mt{};
    int adds{};
    int removes{};
    int object_lookups{};

    float FrameTimeDelta() const noexcept override { return frame_delta; }
    float TimeGlobal() const noexcept override { return float(time_ms) / 1000.f; }
    u32 TimeGlobalMs() const noexcept override { return time_ms; }

    void AddFrameListener(IPhysicsFrameListener& l, bool mt) override
    {
        listener = &l;
        listener_mt = mt;
        ++adds;
    }

    void RemoveFrameListener(IPhysicsFrameListener& l) override
    {
        if (listener == &l)
            listener = nullptr;
        ++removes;
    }

    ISpatial_DB& SpatialSpace() override { return spatial; }

    IGameObject* FindObject(CObjectList&, u16) override
    {
        ++object_lookups;
        return nullptr;
    }
    IPhysicsShellHolder* AsShellHolder(IGameObject*) override { return nullptr; }
    IKinematics* ObjectKinematics(IGameObject*) override { return nullptr; }

    // Advance one engine frame: the clock moves, then the engine ticks its frame sequence.
    void Frame()
    {
        time_ms += u32(frame_delta * 1000.f);
        if (listener)
            listener->OnPhysicsFrame();
    }

private:
    ISpatial_DB spatial{"test physics spatial"};
};

// Skeleton calls are not reached without shells; the adapter only has to be installable.
class NullSkeleton final : public IPhysicsSkeletonAdapter
{
public:
    u16 LL_BoneCount(const IKinematics&) const override { return 0; }
    u16 LL_GetBoneRoot(IKinematics&) const override { return 0; }
    u16 LL_BoneID(IKinematics&, pcstr) const override { return u16(-1); }
    pcstr LL_BoneName_dbg(IKinematics&, u16) const override { return ""; }
    shared_str getDebugName(IKinematics&) const override { return {}; }
    bool LL_GetBoneVisible(IKinematics&, u16) const override { return false; }
    u64 LL_GetBonesVisible(IKinematics&) const override { return 0; }
    CBoneInstance& LL_GetBoneInstance(IKinematics&, u16) const override { std::abort(); }  // never called: no shells
    CBoneData& LL_GetData(IKinematics&, u16) const override { std::abort(); }              // never called: no shells
    const IBoneData& GetBoneData(const IKinematics&, u16) const override { std::abort(); } // never called: no shells
    Fmatrix& LL_GetTransform(IKinematics&, u16) const override { std::abort(); }           // never called: no shells
    void LL_GetBindTransform(IKinematics&, xr_vector<Fmatrix>&) const override {}
    CInifile* LL_UserData(IKinematics&) const override { return nullptr; }
    const Fbox& GetBox(const IKinematics&) const override { return box; }
    void CalculateBones(IKinematics&, bool) const override {}
    void CalculateBones_Invalidate(IKinematics&) const override {}
    void Bone_GetAnimPos(IKinematics&, Fmatrix&, u16, u8, bool) const override {}

private:
    Fbox box{};
};

bool Near(float a, float b, float eps)
{
    return std::fabs(a - b) <= eps;
}

void test_hit_type_values()
{
    // Must match ALife::eHitTypeStrike / eHitTypeExplosion (static_assert in xrGame too).
    CHECK_EQ(u32(hit_type::strike), 7u);
    CHECK_EQ(u32(hit_type::explosion), 8u);
}

void test_host_install()
{
    IPhysics& physics = GetPhysics();
    CHECK(&physics == &GetPhysics());
    CHECK(physics.Host().world == nullptr);
    CHECK(physics.Host().skeleton == nullptr);
    CHECK(physics.World() == nullptr);

    FakeHost host;
    NullSkeleton skeleton;
    physics.InstallHost({&host, &skeleton});
    CHECK(physics.Host().world == &host);
    CHECK(&WorldHost() == &host);
    CHECK(&SkeletonAdapter() == &skeleton);

    physics.InstallHost({});
    CHECK(physics.Host().world == nullptr);
    CHECK(physics.Host().skeleton == nullptr);
}

void test_world_lifecycle(bool mt)
{
    IPhysics& physics = GetPhysics();
    FakeHost host;
    NullSkeleton skeleton;
    physics.InstallHost({&host, &skeleton});

    static CObjectSpace space(nullptr); // no static geometry: an empty level
    IPHWorld* world = physics.CreateWorld(mt, &space, nullptr);
    CHECK(world != nullptr);
    CHECK(physics.World() == world);
    CHECK(physics_world() == world); // legacy free function sees the same world
    CHECK_EQ(host.adds, 1);
    CHECK(host.listener != nullptr);
    CHECK_EQ(host.listener_mt, mt);

    CHECK(Near(world->Gravity(), 2 * 9.81f, 1e-4f));
    world->SetGravity(5.f);
    CHECK(Near(world->Gravity(), 5.f, 1e-6f));

    const u64 steps_before = world->StepsNum();
    for (int i = 0; i < 4; ++i)
        host.Frame();
    // 4 frames of 0.1 s with the default fixed step (0.02 s): the world integrated several steps.
    CHECK(world->StepsNum() > steps_before);
    CHECK(!world->Processing());
    CHECK(world->FrameTime() >= 0.f);

    const u64 steps_frozen = world->StepsNum();
    world->Freeze();
    host.Frame();
    CHECK_EQ(world->StepsNum(), steps_frozen);
    world->UnFreeze();
    host.Frame();
    CHECK(world->StepsNum() > steps_frozen);

    physics.DestroyWorld();
    CHECK(physics.World() == nullptr);
    CHECK(physics_world() == nullptr);
    CHECK_EQ(host.removes, 1);
    CHECK(host.listener == nullptr);
    CHECK_EQ(host.object_lookups, 0);

    physics.InstallHost({});
}

void test_net_state_roundtrip()
{
    PhysicsNetState in{};
    in.linear_vel.set(1.f, -2.f, 3.f);
    in.position.set(10.f, 20.f, -30.f);
    in.quaternion.set(0.5f, 0.5f, 0.5f, 0.5f);
    in.enabled = true;

    NET_Packet P;
    P.write_start();
    in.net_Export(P);

    PhysicsNetState out{};
    out.angular_vel.set(9.f, 9.f, 9.f);
    P.r_seek(0);
    out.net_Load(P);
    CHECK(out.linear_vel.similar(in.linear_vel));
    CHECK(out.position.similar(in.position));
    CHECK(out.previous_position.similar(in.position)); // net_Load copies position
    CHECK(Near(out.quaternion.w, 0.5f, 1e-6f) && Near(out.quaternion.x, 0.5f, 1e-6f));
    CHECK(out.angular_vel.similar(Fvector().set(0.f, 0.f, 0.f))); // not transmitted: reset
    CHECK(out.enabled);
}

void test_net_state_quantized()
{
    const Fvector mn = Fvector().set(-100.f, -100.f, -100.f);
    const Fvector mx = Fvector().set(100.f, 100.f, 100.f);
    PhysicsNetState in{};
    in.position.set(12.5f, -40.f, 99.f);
    in.quaternion.set(1.f, 0.f, 0.f, 0.f); // (w, x, y, z): identity
    in.enabled = false;

    NET_Packet P;
    P.write_start();
    in.net_Save(P, mn, mx);
    CHECK_EQ(P.w_tell(), u32(3 + 4 + 1)); // q8 position, q8 quaternion, enabled

    PhysicsNetState out{};
    P.r_seek(0);
    out.net_Load(P, mn, mx);
    const float q8_step = 200.f / 255.f;
    CHECK(Near(out.position.x, in.position.x, q8_step));
    CHECK(Near(out.position.y, in.position.y, q8_step));
    CHECK(Near(out.position.z, in.position.z, q8_step));
    CHECK(Near(out.quaternion.w, 1.f, 2.f / 255.f));
    CHECK(!out.enabled);
}

void test_bones_data_roundtrip()
{
    PhysicsBonesNetState in;
    CHECK_EQ(in.bones_mask, u64(-1));
    in.bones_mask = 0x00ff00ff00ff00ffull;
    in.root_bone = 3;
    in.set_min_max(Fvector().set(-10.f, -10.f, -10.f), Fvector().set(10.f, 10.f, 10.f));
    for (int i = 0; i < 3; ++i)
    {
        PhysicsNetState s{};
        s.position.set(float(i), float(-i), 0.5f * float(i));
        s.quaternion.set(1.f, 0.f, 0.f, 0.f); // (w, x, y, z): identity
        s.enabled = (i % 2) == 0;
        in.bones.push_back(s);
    }

    NET_Packet P;
    P.write_start();
    in.net_Save(P);

    PhysicsBonesNetState out;
    P.r_seek(0);
    out.net_Load(P);
    CHECK_EQ(out.bones_mask, in.bones_mask);
    CHECK_EQ(out.root_bone, in.root_bone);
    CHECK(out.get_min().similar(in.get_min()));
    CHECK(out.get_max().similar(in.get_max()));
    CHECK_EQ(out.bones.size(), in.bones.size());
    const float q8_step = 20.f / 255.f;
    for (size_t i = 0; i < out.bones.size() && i < in.bones.size(); ++i)
    {
        CHECK(Near(out.bones[i].position.x, in.bones[i].position.x, q8_step));
        CHECK(Near(out.bones[i].position.y, in.bones[i].position.y, q8_step));
        CHECK_EQ(out.bones[i].enabled, in.bones[i].enabled);
    }
}
} // namespace

int main()
{
    Core.Initialize("physics_world", "", /*init_fs=*/false);

    test_hit_type_values();
    test_host_install();
    test_world_lifecycle(/*mt=*/false);
    test_world_lifecycle(/*mt=*/true); // a second world after the first was destroyed
    test_net_state_roundtrip();
    test_net_state_quantized();
    test_bones_data_roundtrip();

    Core._destroy();
    return xr_test::finish("physics_world");
}
