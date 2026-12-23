#pragma once

// L2 `physics` (M3.5 #37): the skeleton operations physics needs from an animated model.
//
// `IKinematics` belongs to L2 `render`; physics may not include it (L2->L2). Physics keeps
// `IKinematics*` as an opaque handle (shell holders hand it over, CPhysicsShell::PKinematics()
// hands it back) and reaches the bones only through this adapter. L3 implements it over
// `Include/xrRender/Kinematics.h` (`src/xrEngine/PhysicsHost.cpp`); tests use a fake skeleton.
// Bone data types (CBoneInstance, CBoneData, IBoneData) are L0 (`core/Animation/Bone.hpp`).
// Method names mirror IKinematics so call sites read the same.

#include "xrCore/xr_types.h"
#include "xrCommon/xr_vector.h"
#include "xrCore/xrstring.h"

class IKinematics;
class CBoneInstance;
class CBoneData;
class IBoneData;
class CInifile;
struct Fmatrix;
struct Fbox3;
using Fbox = Fbox3;

namespace xray::physics
{
class IPhysicsSkeletonAdapter
{
public:
    virtual ~IPhysicsSkeletonAdapter() = default;

    [[nodiscard]] virtual u16 LL_BoneCount(const IKinematics& k) const = 0;
    [[nodiscard]] virtual u16 LL_GetBoneRoot(IKinematics& k) const = 0;
    // BI_NONE when the bone does not exist.
    [[nodiscard]] virtual u16 LL_BoneID(IKinematics& k, pcstr name) const = 0;
    [[nodiscard]] virtual pcstr LL_BoneName_dbg(IKinematics& k, u16 bone) const = 0;
    // Model name for diagnostics (empty outside DEBUG builds).
    [[nodiscard]] virtual shared_str getDebugName(IKinematics& k) const = 0;
    [[nodiscard]] virtual bool LL_GetBoneVisible(IKinematics& k, u16 bone) const = 0;
    [[nodiscard]] virtual u64 LL_GetBonesVisible(IKinematics& k) const = 0;

    [[nodiscard]] virtual CBoneInstance& LL_GetBoneInstance(IKinematics& k, u16 bone) const = 0;
    [[nodiscard]] virtual CBoneData& LL_GetData(IKinematics& k, u16 bone) const = 0;
    [[nodiscard]] virtual const IBoneData& GetBoneData(const IKinematics& k, u16 bone) const = 0;
    [[nodiscard]] virtual Fmatrix& LL_GetTransform(IKinematics& k, u16 bone) const = 0;
    virtual void LL_GetBindTransform(IKinematics& k, xr_vector<Fmatrix>& matrices) const = 0;
    [[nodiscard]] virtual CInifile* LL_UserData(IKinematics& k) const = 0;
    [[nodiscard]] virtual const Fbox& GetBox(const IKinematics& k) const = 0;

    virtual void CalculateBones(IKinematics& k, bool force_exact) const = 0;
    virtual void CalculateBones_Invalidate(IKinematics& k) const = 0;
    virtual void Bone_GetAnimPos(IKinematics& k, Fmatrix& pos, u16 bone, u8 channel_mask,
                                 bool ignore_callbacks) const = 0;
};
} // namespace xray::physics
