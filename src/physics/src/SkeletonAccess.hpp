#pragma once

// Private: IKinematics-shaped access to a skeleton through the installed
// xray::physics::IPhysicsSkeletonAdapter. `skel(K).LL_GetBoneInstance(id)` replaces
// `K->LL_GetBoneInstance(id)` so physics never dereferences the opaque render type.

#include "physics/IPhysics.hpp"

#include "xrCore/Animation/Bone.hpp"

namespace xray::physics
{
class SkeletonRef
{
public:
    explicit SkeletonRef(IKinematics& k) noexcept : m_k(k), m_a(SkeletonAdapter()) {}

    [[nodiscard]] u16 LL_BoneCount() const { return m_a.LL_BoneCount(m_k); }
    [[nodiscard]] u16 LL_GetBoneRoot() const { return m_a.LL_GetBoneRoot(m_k); }
    [[nodiscard]] u16 LL_BoneID(pcstr name) const { return m_a.LL_BoneID(m_k, name); }
    [[nodiscard]] u16 LL_BoneID(const shared_str& name) const { return m_a.LL_BoneID(m_k, name.c_str()); }
    [[nodiscard]] pcstr LL_BoneName_dbg(u16 bone) const { return m_a.LL_BoneName_dbg(m_k, bone); }
    [[nodiscard]] shared_str getDebugName() const { return m_a.getDebugName(m_k); }
    [[nodiscard]] bool LL_GetBoneVisible(u16 bone) const { return m_a.LL_GetBoneVisible(m_k, bone); }
    [[nodiscard]] u64 LL_GetBonesVisible() const { return m_a.LL_GetBonesVisible(m_k); }
    [[nodiscard]] CBoneInstance& LL_GetBoneInstance(u16 bone) const { return m_a.LL_GetBoneInstance(m_k, bone); }
    [[nodiscard]] CBoneData& LL_GetData(u16 bone) const { return m_a.LL_GetData(m_k, bone); }
    [[nodiscard]] const IBoneData& GetBoneData(u16 bone) const { return m_a.GetBoneData(m_k, bone); }
    [[nodiscard]] Fmatrix& LL_GetTransform(u16 bone) const { return m_a.LL_GetTransform(m_k, bone); }
    void LL_GetBindTransform(xr_vector<Fmatrix>& matrices) const { m_a.LL_GetBindTransform(m_k, matrices); }
    [[nodiscard]] CInifile* LL_UserData() const { return m_a.LL_UserData(m_k); }
    [[nodiscard]] const Fbox& GetBox() const { return m_a.GetBox(m_k); }
    void CalculateBones(bool force_exact = false) const { m_a.CalculateBones(m_k, force_exact); }
    void CalculateBones_Invalidate() const { m_a.CalculateBones_Invalidate(m_k); }
    void Bone_GetAnimPos(Fmatrix& pos, u16 bone, u8 channel_mask, bool ignore_callbacks) const
    {
        m_a.Bone_GetAnimPos(m_k, pos, bone, channel_mask, ignore_callbacks);
    }

private:
    IKinematics& m_k;
    IPhysicsSkeletonAdapter& m_a;
};
} // namespace xray::physics

[[nodiscard]] inline xray::physics::SkeletonRef skel(IKinematics& k) noexcept
{
    return xray::physics::SkeletonRef(k);
}
[[nodiscard]] inline xray::physics::SkeletonRef skel(IKinematics* k) noexcept
{
    VERIFY(k);
    return xray::physics::SkeletonRef(*k);
}
