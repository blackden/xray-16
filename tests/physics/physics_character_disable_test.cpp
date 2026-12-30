// L2 `physics`: regression tests for CPHSimpleCharacter ARM64/non-FTZ subnormal handling and
// SafeAndLimitVelocity() zero-velocity division guard.
//
// Reproduces the macOS arm64 `dBodyStateValide(m_body)` abort in PHInterpolation::ResetPositions()
// when Disabling() fires during PhDataUpdate() before angular velocity / rotation are cleared, or
// when ODE leaves FP_SUBNORMAL components in body rotation/velocity/force/torque.

#include "common/temp_dir.hpp"
#include "common/xr_test.hpp"

#include "core/xrCore.h"
#include "core/FS.h"
#include "vfs/vfs.h"
#include "vfs/xr_ini.h"
#include "Common/LevelStructure.hpp"
#include "cdb/ISpatial.h"
#include "cdb/xrCDB.h"
#include "cdb/xr_area.h"
#include "materials/GameMtlLib.h"
#include "physics/IPhysics.hpp"
#include "xrPhysics/DisablingParams.h"
#include "xrPhysics/IPHWorld.h"
#include "xrPhysics/PHCharacter.h"

#include <ode/objects.h>

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace
{
using namespace xray::physics;

class FakeHost final : public IPhysicsWorldHost
{
public:
    float frame_delta{0.02f};
    u32 time_ms{1000};
    IPhysicsFrameListener* listener{};

    float FrameTimeDelta() const noexcept override { return frame_delta; }
    float TimeGlobal() const noexcept override { return float(time_ms) / 1000.f; }
    u32 TimeGlobalMs() const noexcept override { return time_ms; }

    void AddFrameListener(IPhysicsFrameListener& l, bool) override { listener = &l; }
    void RemoveFrameListener(IPhysicsFrameListener& l) override
    {
        if (listener == &l)
            listener = nullptr;
    }

    ISpatial_DB& SpatialSpace() override { return spatial; }
    IGameObject* FindObject(CObjectList&, u16) override { return nullptr; }
    IPhysicsShellHolder* AsShellHolder(IGameObject*) override { return nullptr; }
    IKinematics* ObjectKinematics(IGameObject*) override { return nullptr; }

    void Frame()
    {
        time_ms += u32(frame_delta * 1000.f);
        if (listener)
            listener->OnPhysicsFrame();
    }

private:
    ISpatial_DB spatial{"test character spatial"};
};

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
    CBoneInstance& LL_GetBoneInstance(IKinematics&, u16) const override { std::abort(); }
    CBoneData& LL_GetData(IKinematics&, u16) const override { std::abort(); }
    const IBoneData& GetBoneData(const IKinematics&, u16) const override { std::abort(); }
    Fmatrix& LL_GetTransform(IKinematics&, u16) const override { std::abort(); }
    void LL_GetBindTransform(IKinematics&, xr_vector<Fmatrix>&) const override {}
    CInifile* LL_UserData(IKinematics&) const override { return nullptr; }
    const Fbox& GetBox(const IKinematics&) const override { return box; }
    void CalculateBones(IKinematics&, bool) const override {}
    void CalculateBones_Invalidate(IKinematics&) const override {}
    void Bone_GetAnimPos(IKinematics&, Fmatrix&, u16, u8, bool) const override {}

private:
    Fbox box{};
};

void WriteMinimalGameMtl(const std::filesystem::path& path)
{
    CMemoryWriter writer;

    writer.open_chunk(GAMEMTLS_CHUNK_VERSION);
    writer.w_u16(static_cast<u16>(GAMEMTL_VERSION_COP));
    writer.close_chunk();

    writer.open_chunk(GAMEMTLS_CHUNK_AUTOINC);
    writer.w_u32(1); // material_index
    writer.w_u32(1); // material_pair_index
    writer.close_chunk();

    writer.open_chunk(GAMEMTLS_CHUNK_MTLS);
    writer.open_chunk(0);
    {
        writer.open_chunk(GAMEMTL_CHUNK_MAIN);
        writer.w_u32(0);
        writer.w_stringZ("default");
        writer.close_chunk();

        writer.open_chunk(GAMEMTL_CHUNK_FLAGS);
        writer.w_u32(0);
        writer.close_chunk();

        writer.open_chunk(GAMEMTL_CHUNK_PHYSICS);
        writer.w_float(1.f);
        writer.w_float(1.f);
        writer.w_float(1.f);
        writer.w_float(0.f);
        writer.w_float(0.f);
        writer.close_chunk();

        writer.open_chunk(GAMEMTL_CHUNK_FACTORS);
        writer.w_float(1.f);
        writer.w_float(1.f);
        writer.w_float(1.f);
        writer.w_float(1.f);
        writer.close_chunk();

        writer.open_chunk(GAMEMTL_CHUNK_FACTORS_MP);
        writer.w_float(1.f);
        writer.close_chunk();
    }
    writer.close_chunk();
    writer.close_chunk();

    writer.open_chunk(GAMEMTLS_CHUNK_MTLS_PAIR);
    writer.open_chunk(0);
    {
        writer.open_chunk(GAMEMTLPAIR_CHUNK_PAIR);
        writer.w_u32(0);
        writer.w_u32(0);
        writer.w_u32(0);
        writer.w_u32(u32(-1));
        writer.w_u32(0);
        writer.close_chunk();

        writer.open_chunk(GAMEMTLPAIR_CHUNK_BREAKING);
        writer.w_stringZ("");
        writer.close_chunk();

        writer.open_chunk(GAMEMTLPAIR_CHUNK_STEP);
        writer.w_stringZ("");
        writer.close_chunk();

        writer.open_chunk(GAMEMTLPAIR_CHUNK_COLLIDE);
        writer.w_stringZ("");
        writer.w_stringZ("");
        writer.w_stringZ("");
        writer.close_chunk();
    }
    writer.close_chunk();
    writer.close_chunk();

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(writer.pointer()), static_cast<std::streamsize>(writer.size()));
}

void CheckVecValid(const dReal* v)
{
    CHECK(_valid(v[0]));
    CHECK(_valid(v[1]));
    CHECK(_valid(v[2]));
}

void CheckBodyValid(dBodyID body)
{
    CHECK(body != nullptr);
    if (!body)
        return;

    const dReal* R = dBodyGetRotation(body);
    CHECK(_valid(R[0]) && _valid(R[1]) && _valid(R[2]));
    CHECK(_valid(R[4]) && _valid(R[5]) && _valid(R[6]));
    CHECK(_valid(R[8]) && _valid(R[9]) && _valid(R[10]));

    CheckVecValid(dBodyGetPosition(body));
    CheckVecValid(dBodyGetLinearVel(body));
    CheckVecValid(dBodyGetAngularVel(body));
    CheckVecValid(dBodyGetForce(body));
    CheckVecValid(dBodyGetTorque(body));
}

void InjectSubnormals(dBodyID body, bool include_force_torque)
{
    constexpr dReal kSubnormalR2 = 3.9222344e-41f;
    constexpr dReal kSubnormalAvel = 1.4012985e-42f;
    constexpr dReal kSubnormalLvel = -2.8025969e-43f;
    constexpr dReal kSubnormalForce = 7.0064923e-43f;
    constexpr dReal kSubnormalTorque = -9.8090893e-43f;

    CHECK_EQ(std::fpclassify(kSubnormalR2), FP_SUBNORMAL);

    // Mutate R[2] directly to match the lldb ARM64 state (m_body->posr.R[2] == 3.9222344e-41).
    const_cast<dReal*>(dBodyGetRotation(body))[2] = kSubnormalR2;
    dBodySetAngularVel(body, kSubnormalAvel, -kSubnormalAvel, kSubnormalR2);
    dBodySetLinearVel(body, kSubnormalLvel, 0.f, -kSubnormalLvel);
    if (include_force_torque)
    {
        dBodySetForce(body, kSubnormalForce, 0.f, -kSubnormalForce);
        dBodySetTorque(body, kSubnormalTorque, kSubnormalForce, 0.f);
    }
}

void BuildFloorObjectSpace(CObjectSpace& space)
{
    std::vector<Fvector> verts = {
        Fvector().set(-50.f, 0.f, -50.f),
        Fvector().set(-50.f, 0.f, 50.f),
        Fvector().set(50.f, 0.f, -50.f),
        Fvector().set(50.f, 0.f, 50.f),
    };
    std::vector<CDB::TRI> tris(2);
    tris[0].verts[0] = 0;
    tris[0].verts[1] = 1;
    tris[0].verts[2] = 2;
    tris[0].material = 0;
    tris[1].verts[0] = 3;
    tris[1].verts[1] = 2;
    tris[1].verts[2] = 1;
    tris[1].material = 0;

    hdrCFORM hdr{};
    hdr.version = CFORM_CURRENT_VERSION;
    hdr.vertcount = static_cast<u32>(verts.size());
    hdr.facecount = static_cast<u32>(tris.size());
    hdr.aabb.set(Fvector().set(-100.f, -100.f, -100.f), Fvector().set(100.f, 100.f, 100.f));

    space.Create(verts.data(), tris.data(), hdr, nullptr, nullptr, nullptr, nullptr, nullptr);
}
} // namespace

int main()
{
    xr_test::TempDir root("physics_char_disable");
    CHECK(root.ok());
    if (!root.ok())
        return xr_test::finish("physics_character_disable");

    std::filesystem::create_directories(root.path() / "gamedata");
    std::filesystem::create_directories(root.path() / "appdata" / "logs");
    xr_test::WriteFile(root.path() / "fsgame.ltx", "$arch_dir$ = false| false| $fs_root$\r\n"
                                                   "$game_data$ = true| true| $fs_root$| gamedata\\\r\n"
                                                   "$app_data_root$ = false| false| $fs_root$| appdata\\\r\n"
                                                   "$logs$ = true| false| $app_data_root$| logs\\\r\n");
    WriteMinimalGameMtl(root.path() / "gamedata" / "gamemtl.xr");

    const std::string fsgame = (root.path() / "fsgame.ltx").string();
    xray::vfs::RegisterCoreHooks();
    Core.Initialize("physics_character_disable", "-no_cdb_cache", /*init_fs=*/true, fsgame.c_str());

    GMLib.Load();

    {
        IPhysics& physics = GetPhysics();
        FakeHost host;
        NullSkeleton skeleton;
        Fbox spatial_bounds;
        spatial_bounds.set(Fvector().set(-100.f, -100.f, -100.f), Fvector().set(100.f, 100.f, 100.f));
        host.SpatialSpace().initialize(spatial_bounds);
        physics.InstallHost({&host, &skeleton});

        CObjectSpace space(&host.SpatialSpace());
        BuildFloorObjectSpace(space);

        IPHWorld* world = physics.CreateWorld(false, &space, nullptr);
        CHECK(world != nullptr);

        CPHCharacter* ch = create_ai_character();
        CHECK(ch != nullptr);

        dVector3 sizes = {0.6f, 1.8f, 0.6f};
        ch->Create(sizes);
        ch->SetMaterial(0);
        ch->SetPosition(Fvector().set(0.f, 0.0f, 0.f));

        dBodyID body = ch->get_body();
        CHECK(body != nullptr);

        // 1. Real world-step disabling path with FP_SUBNORMAL rotation/avel/lvel/force/torque.
        // Inject subnormals before every frame until Disabling() transitions the character to disabled.
        bool disabled_by_world = false;
        for (int frame = 0; frame < 120; ++frame)
        {
            if (ch->IsEnabled())
                InjectSubnormals(body, /*include_force_torque=*/true);

            host.Frame();

            if (!ch->IsEnabled())
            {
                disabled_by_world = true;
                break;
            }
        }
        CHECK(disabled_by_world);
        CheckBodyValid(body);
        const dReal* rot = dBodyGetRotation(body);
        CHECK_NEAR(rot[0], 1.f, 1e-6f);
        CHECK_NEAR(rot[2], 0.f, 0.f);
        CHECK_NEAR(rot[5], 1.f, 1e-6f);
        CHECK_NEAR(rot[10], 1.f, 1e-6f);

        // 2. Direct SetPosition() and Disable() paths with injected FP_SUBNORMAL state.
        ch->Enable();
        CHECK(ch->IsEnabled());
        InjectSubnormals(body, /*include_force_torque=*/true);
        ch->SetPosition(Fvector().set(1.f, 0.f, 1.f));
        CheckBodyValid(body);

        InjectSubnormals(body, /*include_force_torque=*/true);
        ch->Disable();
        CHECK(!ch->IsEnabled());
        CheckBodyValid(body);

        // 3. SafeAndLimitVelocity() zero-velocity + b_external_impulse + sq_mag > EPS_L guard.
        ch->Enable();
        ch->SetPosition(Fvector().set(0.f, 1.f, 0.f));
        ch->SetAcceleration(Fvector().set(10.f, 0.f, 0.f));
        ch->ApplyImpulse(Fvector().set(1.f, 0.f, 0.f), 0.f);
        ch->PhDataUpdate(0.01f);
        Fvector vel{};
        ch->GetVelocity(vel);
        CHECK(_valid(vel.x) && _valid(vel.y) && _valid(vel.z));
        CheckBodyValid(body);

        // 4. Air drag force calculation producing subnormal force component in PhDataUpdate().
        dBodySetLinearVel(body, 1.f, 2e-38f, 0.f);
        dBodySetForce(body, 0.f, 0.f, 0.f);
        ch->PhDataUpdate(0.01f);
        CheckBodyValid(body);

        ch->Destroy();
        xr_delete(ch);

        physics.DestroyWorld();
        physics.InstallHost({});
    }

    GMLib.Unload();
    Core._destroy();
    return xr_test::finish("physics_character_disable");
}
