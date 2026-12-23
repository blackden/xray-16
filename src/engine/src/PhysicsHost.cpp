// L3 implementation of the L2 `physics` host contracts (M3.5 #37).

#include "stdafx.h"

#include "PhysicsHost.h"

#include "device.h"
#include "EngineContext.hpp"
#include "IGame_Persistent.h"
#include "xr_object.h"
#include "xr_object_list.h"

#include "Include/xrRender/Kinematics.h"
#include "Include/xrRender/RenderVisual.h"

#include "physics/IPhysics.hpp"
#include "xrPhysics/IPhysicsShellHolder.h"

#include <memory>

namespace xray::engine
{
namespace
{
// Ticks one physics frame listener from the engine frame sequence.
class PhysicsFrameBridge final : public pureFrame
{
public:
    explicit PhysicsFrameBridge(physics::IPhysicsFrameListener& listener) : m_listener(listener) {}
    void OnFrame() override { m_listener.OnPhysicsFrame(); }
    [[nodiscard]] physics::IPhysicsFrameListener& Listener() const noexcept { return m_listener; }

private:
    physics::IPhysicsFrameListener& m_listener;
};

class EnginePhysicsWorldHost final : public physics::IPhysicsWorldHost
{
public:
    float FrameTimeDelta() const noexcept override { return xray::engine::GetDevice().fTimeDelta; }
    float TimeGlobal() const noexcept override { return xray::engine::GetDevice().fTimeGlobal; }
    u32 TimeGlobalMs() const noexcept override { return xray::engine::GetDevice().dwTimeGlobal; }

    void AddFrameListener(physics::IPhysicsFrameListener& listener, bool mt) override
    {
        auto& bridge = m_bridges.emplace_back(std::make_unique<PhysicsFrameBridge>(listener));
        xray::engine::GetDevice().AddSeqFrame(bridge.get(), mt);
    }

    void RemoveFrameListener(physics::IPhysicsFrameListener& listener) override
    {
        for (auto it = m_bridges.begin(); it != m_bridges.end();)
        {
            if (&(*it)->Listener() == &listener)
            {
                xray::engine::GetDevice().RemoveSeqFrame(it->get());
                it = m_bridges.erase(it);
            }
            else
                ++it;
        }
    }

    ISpatial_DB& SpatialSpace() override
    {
        VERIFY2(g_pGamePersistent, "physics: no game persistent (spatial space) yet");
        return g_pGamePersistent->SpatialSpacePhysic;
    }

    IGameObject* FindObject(CObjectList& objects, u16 id) override { return objects.net_Find(id); }

    IPhysicsShellHolder* AsShellHolder(IGameObject* object) override
    {
        return object ? dynamic_cast<IPhysicsShellHolder*>(object) : nullptr;
    }

    IKinematics* ObjectKinematics(IGameObject* object) override
    {
        return object ? PKinematics(object->Visual()) : nullptr;
    }

private:
    xr_vector<std::unique_ptr<PhysicsFrameBridge>> m_bridges;
};

class RenderSkeletonAdapter final : public physics::IPhysicsSkeletonAdapter
{
public:
    u16 LL_BoneCount(const IKinematics& k) const override { return k.LL_BoneCount(); }
    u16 LL_GetBoneRoot(IKinematics& k) const override { return k.LL_GetBoneRoot(); }
    u16 LL_BoneID(IKinematics& k, pcstr name) const override { return k.LL_BoneID(name); }
    pcstr LL_BoneName_dbg(IKinematics& k, u16 bone) const override { return k.LL_BoneName_dbg(bone); }
    shared_str getDebugName(IKinematics& k) const override
    {
#ifdef DEBUG
        return k.getDebugName();
#else
        (void)k;
        return {};
#endif
    }
    bool LL_GetBoneVisible(IKinematics& k, u16 bone) const override { return !!k.LL_GetBoneVisible(bone); }
    u64 LL_GetBonesVisible(IKinematics& k) const override { return k.LL_GetBonesVisible(); }

    CBoneInstance& LL_GetBoneInstance(IKinematics& k, u16 bone) const override { return k.LL_GetBoneInstance(bone); }
    CBoneData& LL_GetData(IKinematics& k, u16 bone) const override { return k.LL_GetData(bone); }
    const IBoneData& GetBoneData(const IKinematics& k, u16 bone) const override { return k.GetBoneData(bone); }
    Fmatrix& LL_GetTransform(IKinematics& k, u16 bone) const override { return k.LL_GetTransform(bone); }
    void LL_GetBindTransform(IKinematics& k, xr_vector<Fmatrix>& matrices) const override
    {
        k.LL_GetBindTransform(matrices);
    }
    CInifile* LL_UserData(IKinematics& k) const override { return k.LL_UserData(); }
    const Fbox& GetBox(const IKinematics& k) const override { return k.GetBox(); }

    void CalculateBones(IKinematics& k, bool force_exact) const override { k.CalculateBones(force_exact); }
    void CalculateBones_Invalidate(IKinematics& k) const override { k.CalculateBones_Invalidate(); }
    void Bone_GetAnimPos(IKinematics& k, Fmatrix& pos, u16 bone, u8 channel_mask, bool ignore_callbacks) const override
    {
        k.Bone_GetAnimPos(pos, bone, channel_mask, ignore_callbacks);
    }
};

EnginePhysicsWorldHost s_world_host;
RenderSkeletonAdapter s_skeleton_adapter;
} // namespace

void InstallPhysicsHost(EngineContext& context)
{
    physics::IPhysics& service = physics::GetPhysics();
    service.InstallHost({&s_world_host, &s_skeleton_adapter});
    context.physics = &service;
}

void RemovePhysicsHost(EngineContext& context)
{
    physics::GetPhysics().InstallHost({});
    context.physics = nullptr;
}
} // namespace xray::engine
