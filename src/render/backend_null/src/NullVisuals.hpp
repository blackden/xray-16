#pragma once

#include "core/xrCore.h"
#include "core/Animation/Bone.hpp"
#include "core/Animation/SkeletonMotions.hpp"
#include "core/FMesh.hpp"
#include "render/vis_common.h"

class IReader;
class CInifile;

#include "Include/xrRender/Kinematics.h"
#include "Include/xrRender/KinematicsAnimated.h"
#include "Include/xrRender/ParticleCustom.h"
#include "Include/xrRender/RenderVisual.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace xray::render
{
class IRenderEngineHost;

class NullModelPool;

class NullParticleCustom final : public IRenderVisual, public IParticleCustom
{
public:
    explicit NullParticleCustom(pcstr name);
    ~NullParticleCustom() override = default;

    vis_data& getVisData() override { return m_vis; }
    u32 getType() const override { return MT_PARTICLE_EFFECT; }
#ifdef DEBUG
    shared_str getDebugName() override { return m_name; }
#endif
    IParticleCustom* dcast_ParticleCustom() override { return this; }

    void OnDeviceCreate() override {}
    void OnDeviceDestroy() override {}
    void UpdateParent(const Fmatrix& m, const Fvector& velocity, BOOL bXFORM) override;
    void OnFrame(u32 dt) override;
    void Play() override { m_playing = TRUE; }
    void Stop(BOOL bDefferedStop = TRUE) override;
    BOOL IsPlaying() override { return m_playing; }
    u32 ParticlesCount() override { return 0; }
    float GetTimeLimit() override { return 1.0f; }
    const shared_str Name() override { return m_name; }
    void SetHudMode(BOOL b) override { m_hud_mode = b; }
    BOOL GetHudMode() override { return m_hud_mode; }

private:
    vis_data m_vis{};
    shared_str m_name;
    Fmatrix m_xform{Fidentity};
    BOOL m_playing{FALSE};
    BOOL m_hud_mode{FALSE};
};

class NullVisual : public IRenderVisual
{
public:
    NullVisual() = default;
    ~NullVisual() override;

    vis_data& getVisData() override { return m_vis; }
    u32 getType() const override { return m_type; }
#ifdef DEBUG
    shared_str getDebugName() override { return m_dbg_name; }
#endif
    IRenderVisual* getSubModel(u8 idx) override { return idx < m_children.size() ? m_children[idx] : nullptr; }

    virtual void Load(pcstr name, IReader* data, u32 dw_flags, NullModelPool& pool);
    virtual void CopyFrom(const NullVisual& src, NullModelPool& pool);
    virtual void Spawn() {}
    virtual void Depart() {}
    virtual void Release();

    void SetType(u32 type) noexcept { m_type = type; }
    void SetDebugName(pcstr name) { m_dbg_name = name ? name : ""; }

protected:
    vis_data m_vis{};
    u32 m_type{MT_NORMAL};
    shared_str m_dbg_name;
    xr_vector<NullVisual*> m_children;
    bool m_dont_delete{false};
};

struct NullSharedSkeleton
{
    ~NullSharedSkeleton();

    CInifile* user_data{nullptr};
    vecBones* bones{nullptr};
    IKinematics::accel* bone_map_n{nullptr};
    IKinematics::accel* bone_map_p{nullptr};
    u16 root_bone{0};
    Flags64 initial_visimask{};
};

class NullKinematics : public NullVisual, public IKinematics
{
public:
    explicit NullKinematics(IRenderEngineHost* const* host_ptr) : m_host_ptr(host_ptr) {}
    ~NullKinematics() override;

    void Load(pcstr name, IReader* data, u32 dw_flags, NullModelPool& pool) override;
    void CopyFrom(const NullVisual& src, NullModelPool& pool) override;
    void Spawn() override;
    void Depart() override;
    void Release() override;

#ifdef DEBUG
    shared_str getDebugName() override { return m_dbg_name; }
    void DebugRender(Fmatrix&) override {}
#endif

    void Bone_Calculate(CBoneData* bd, Fmatrix* parent) override;
    void Bone_GetAnimPos(Fmatrix& pos, u16 id, u8 channel_mask, bool ignore_callbacks) override;

    bool PickBone(const Fmatrix& parent_xform, pick_result& r, float dist, const Fvector& start, const Fvector& dir,
                  u16 bone_id) override;
    void EnumBoneVertices(SEnumVerticesCallback&, u16) override {}

    u16 LL_BoneID(LPCSTR B) override;
    u16 LL_BoneID(const shared_str& B) override;
    LPCSTR LL_BoneName_dbg(u16 ID) override;

    CInifile* LL_UserData() override { return m_shared ? m_shared->user_data : nullptr; }
    accel* LL_Bones() override { return m_shared ? m_shared->bone_map_n : nullptr; }
    CBoneInstance& LL_GetBoneInstance(u16 bone_id) override;
    CBoneData& LL_GetData(u16 bone_id) override;
    const IBoneData& GetBoneData(u16 bone_id) const override;
    u16 LL_BoneCount() const override;
    u16 LL_VisibleBoneCount() override;
    Fmatrix& LL_GetTransform(u16 bone_id) override { return LL_GetBoneInstance(bone_id).mTransform; }
    const Fmatrix& LL_GetTransform(u16 bone_id) const override;
    Fmatrix& LL_GetTransform_R(u16 bone_id) override { return LL_GetBoneInstance(bone_id).mRenderTransform; }
    Fobb& LL_GetBox(u16 bone_id) override;
    const Fbox& GetBox() const override { return m_vis.box; }
    void LL_GetBindTransform(xr_vector<Fmatrix>& matrices) override;
    int LL_GetBoneGroups(xr_vector<xr_vector<u16>>& groups) override;

    u16 LL_GetBoneRoot() override { return m_root_bone; }
    void LL_SetBoneRoot(u16 bone_id) override;

    BOOL LL_GetBoneVisible(u16 bone_id) override;
    void LL_SetBoneVisible(u16 bone_id, BOOL val, BOOL bRecursive) override;
    u64 LL_GetBonesVisible() override;
    void LL_SetBonesVisible(u64 mask) override;

    void LL_AddTransformToBone(KinematicsABT::additional_bone_transform& offset) override;
    void LL_ClearAdditionalTransform(u16 bone_id) override;

    void CalculateBones(BOOL bForceExact = FALSE) override;
    void CalculateBones_Invalidate() override;
    void Callback(UpdateCallback C, void* Param) override
    {
        m_update_callback = C;
        m_update_callback_param = Param;
    }

    void SetUpdateCallback(UpdateCallback pCallback) override { m_update_callback = pCallback; }
    void SetUpdateCallbackParam(void* pCallbackParam) override { m_update_callback_param = pCallbackParam; }
    UpdateCallback GetUpdateCallback() override { return m_update_callback; }
    void* GetUpdateCallbackParam() override { return m_update_callback_param; }

    IRenderVisual* dcast_RenderVisual() override { return this; }
    IKinematics* dcast_PKinematics() override { return this; }
    IKinematicsAnimated* dcast_PKinematicsAnimated() override { return nullptr; }

protected:
    void InitBoneInstances();
    virtual void OnCalculateBones() {}
    virtual void BuildBoneMatrix(const CBoneData* bd, CBoneInstance& bi, const Fmatrix* parent, u8 channel_mask);
    void CalculateBonesAdditionalTransforms(const CBoneData* bd, CBoneInstance& bi);
    void CLBone(const CBoneData* bd, CBoneInstance& bi, const Fmatrix* parent, u8 channel_mask);
    void BoneChainCalculate(const CBoneData* bd, CBoneInstance& bi, u8 channel_mask, bool ignore_callbacks);
    u32 CurrentTimeMs() const noexcept;

    IRenderEngineHost* const* m_host_ptr{nullptr};
    std::shared_ptr<NullSharedSkeleton> m_shared;
    xr_vector<CBoneInstance> m_bone_instances;
    xr_vector<KinematicsABT::additional_bone_transform> m_bones_offsets;
    NullVisual* m_lod{nullptr};
    u16 m_root_bone{0};
    Flags64 m_visimask{};
    mutable std::recursive_mutex m_ucalc_mutex;
    std::atomic<u32> m_ucalc_time{u32(-1)};
    std::atomic<bool> m_ucalc_invalidated{false};
    bool m_in_ucalc{false};
    UpdateCallback m_update_callback{nullptr};
    void* m_update_callback_param{nullptr};
};

class NullKinematicsAnimated final : public NullKinematics, public IKinematicsAnimated
{
public:
    explicit NullKinematicsAnimated(IRenderEngineHost* const* host_ptr) : NullKinematics(host_ptr) {}
    ~NullKinematicsAnimated() override = default;

    void Load(pcstr name, IReader* data, u32 dw_flags, NullModelPool& pool) override;
    void CopyFrom(const NullVisual& src, NullModelPool& pool) override;
    void Spawn() override;

    void OnCalculateBones() override { UpdateTracks(); }

#ifdef DEBUG
    std::pair<LPCSTR, LPCSTR> LL_MotionDefName_dbg(MotionID ID) override;
    void LL_DumpBlends_dbg() override {}
#endif

    u32 LL_PartBlendsCount(u32 bone_part_id) override;
    CBlend* LL_PartBlend(u32 bone_part_id, u32 n) override;
    void LL_IterateBlends(IterateBlendsCallback& callback) override;

    u16 LL_MotionsSlotCount() override { return static_cast<u16>(m_motions.size()); }
    const shared_motions& LL_MotionsSlot(u16 idx) override { return m_motions[idx].motions; }
    CMotionDef* LL_GetMotionDef(MotionID id) override;
    CMotion* LL_GetRootMotion(MotionID id) override;
    CMotion* LL_GetMotion(MotionID id, u16 bone_id) override;

    void LL_BuldBoneMatrixDequatize(const CBoneData* bd, u8 channel_mask, SKeyTable& keys) override;
    void LL_BoneMatrixBuild(CBoneInstance& bi, const Fmatrix* parent, const SKeyTable& keys) override;

    void LL_AddTransformToBone(KinematicsABT::additional_bone_transform& offset) override
    {
        NullKinematics::LL_AddTransformToBone(offset);
    }
    void LL_ClearAdditionalTransform(u16 bone_id) override { NullKinematics::LL_ClearAdditionalTransform(bone_id); }

    IBlendDestroyCallback* GetBlendDestroyCallback() override { return m_blend_destroy_callback; }
    void SetBlendDestroyCallback(IBlendDestroyCallback* cb) override { m_blend_destroy_callback = cb; }
    void SetUpdateTracksCalback(IUpdateTracksCallback* callback) override { m_update_tracks_callback = callback; }
    IUpdateTracksCallback* GetUpdateTracksCalback() override { return m_update_tracks_callback; }

    MotionID LL_MotionID(LPCSTR B) override;
    u16 LL_PartID(LPCSTR B) override;

    CBlend* LL_PlayCycle(u16 partition, MotionID motion, BOOL bMixing, float blendAccrue, float blendFalloff,
                         float Speed, BOOL noloop, PlayCallback Callback, LPVOID CallbackParam,
                         u8 channel = 0) override;
    CBlend* LL_PlayCycle(u16 partition, MotionID motion, BOOL bMixIn, PlayCallback Callback, LPVOID CallbackParam,
                         u8 channel = 0) override;
    void LL_CloseCycle(u16 partition, u8 mask_channel = (1 << 0)) override;
    void LL_SetChannelFactor(u16 channel, float factor) override;

    void UpdateTracks() override;
    void LL_UpdateTracks(float dt, bool b_force, bool leave_blends) override;

    MotionID ID_Cycle(LPCSTR N) override;
    MotionID ID_Cycle_Safe(LPCSTR N) override;
    MotionID ID_Cycle(shared_str N) override;
    MotionID ID_Cycle_Safe(shared_str N) override;
    CBlend* PlayCycle(LPCSTR N, BOOL bMixIn = TRUE, PlayCallback Callback = nullptr, LPVOID CallbackParam = nullptr,
                      u8 channel = 0) override;
    CBlend* PlayCycle(MotionID M, BOOL bMixIn = TRUE, PlayCallback Callback = nullptr, LPVOID CallbackParam = nullptr,
                      u8 channel = 0) override;
    CBlend* PlayCycle(u16 partition, MotionID M, BOOL bMixIn = TRUE, PlayCallback Callback = nullptr,
                      LPVOID CallbackParam = nullptr, u8 channel = 0) override;

    MotionID ID_FX(LPCSTR N) override;
    MotionID ID_FX_Safe(LPCSTR N) override;
    CBlend* PlayFX(LPCSTR N, float power_scale) override;
    CBlend* PlayFX(MotionID M, float power_scale) override;
    CBlend* PlayFX_Safe(cpcstr N, float power_scale) override;

    const CPartition& partitions() const override;

    IRenderVisual* dcast_RenderVisual() override { return this; }
    IKinematics* dcast_PKinematics() override { return this; }
    IKinematicsAnimated* dcast_PKinematicsAnimated() override { return this; }

    float get_animation_length(MotionID motion_ID) override;

private:
    struct SMotionsSlot
    {
        shared_motions motions;
        BoneMotionsVec bone_motions;
    };

    void InitBlendStartup();
    void InitBlendInstances();
    void BlendAdd(u16 bone_id, CBlend* handle);
    CBlend* CreateBlend();
    void FadeCycle(u16 part, float falloff, u8 mask_channel);
    void BoneMotionStart(CBoneData* bd, CBlend* handle);
    void BoneMotionStop(CBoneData* bd, CBlend* handle);
    void DestroyCycle(CBlend& B);
    void BuildBoneMatrix(const CBoneData* bd, CBoneInstance& bi, const Fmatrix* parent, u8 channel_mask) override;

    xr_vector<SMotionsSlot> m_motions;
    CPartition* m_partition{nullptr};
    xr_vector<xr_vector<CBlend*>> m_blend_instances;
    svector<CBlend, MAX_BLENDED_POOL> m_blend_pool;
    xr_vector<CBlend*> m_blend_cycles[MAX_PARTS];
    xr_vector<CBlend*> m_blend_fx;
    float m_channel_factors[MAX_CHANNELS]{1.f, 1.f, 1.f, 1.f};
    IBlendDestroyCallback* m_blend_destroy_callback{nullptr};
    IUpdateTracksCallback* m_update_tracks_callback{nullptr};
    u32 m_update_last_time{0};
    mutable u32 m_fallback_time_ms{0};
    u32 m_fallback_frame{0};
};

class NullModelPool final
{
public:
    explicit NullModelPool(IRenderEngineHost* const* host_ptr);
    ~NullModelPool();

    NullModelPool(const NullModelPool&) = delete;
    NullModelPool& operator=(const NullModelPool&) = delete;

    IRenderVisual* Create(pcstr name, IReader* data = nullptr);
    IRenderVisual* CreateChild(pcstr name, IReader* data);
    IRenderVisual* Duplicate(IRenderVisual* visual);
    IRenderVisual* CreateParticles(pcstr name);
    void Delete(IRenderVisual*& visual, bool discard);
    void Clear(bool complete);
    void Destroy();

private:
    std::unique_ptr<NullVisual> Instantiate(u32 type);
    NullVisual* LoadBase(pcstr name, IReader* data, bool allow_register);
    NullVisual* FindBase(pcstr low_name) const;
    static std::string NormalizeModelName(pcstr name);

    IRenderEngineHost* const* m_host_ptr{nullptr};
    bool m_owns_motions_container{false};
    bool m_force_discard{false};
    bool m_allow_children_duplicate{true};
    std::unordered_map<std::string, std::unique_ptr<NullVisual>> m_bases;
    std::unordered_map<std::string, std::vector<NullVisual*>> m_pool;
    std::unordered_map<IRenderVisual*, std::string> m_registry;
    std::vector<std::unique_ptr<NullVisual>> m_children_owned;
};
} // namespace xray::render
