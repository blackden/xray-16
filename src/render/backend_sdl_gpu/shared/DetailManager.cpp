// DetailManager.cpp: implementation of the CDetailManager class.
//
//////////////////////////////////////////////////////////////////////

#include "stdafx.h"
#pragma hdrstop

#include "DetailManager.h"
#include "cdb/Intersect.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>

#ifdef _EDITOR
#include "ESceneClassList.h"
#include "Scene.h"
#include "SceneObject.h"
#include "IGame_Persistent.h"
#include "Environment.h"
#else

#include "xrCore/Threading/TaskManager.hpp"

#if defined(XR_ARCHITECTURE_X64)
#include <xmmintrin.h>
#elif defined(XR_ARCHITECTURE_ARM64)
#include "sse2neon/sse2neon.h"
#else
#error Add your platform here
#endif
#endif

namespace xray::render::RENDER_NAMESPACE
{
//--------------------------------------------------- Decompression
static int magic4x4[4][4] = {{0, 14, 3, 13}, {11, 5, 8, 6}, {12, 2, 15, 1}, {7, 9, 4, 10}};

void bwdithermap(int levels, int magic[16][16])
{
    /* Get size of each step */
    float N = 255.0f / (levels - 1);

    /*
     * Expand 4x4 dither pattern to 16x16.  4x4 leaves obvious patterning,
     * and doesn't give us full intensity range (only 17 sublevels).
     *
     * magicfact is (N - 1)/16 so that we get numbers in the matrix from 0 to
     * N - 1: mod N gives numbers in 0 to N - 1, don't ever want all
     * pixels incremented to the next level (this is reserved for the
     * pixel value with mod N == 0 at the next level).
     */

    float magicfact = (N - 1) / 16;
    for (int i = 0; i < 4; i++)
    {
        for (int j = 0; j < 4; j++)
        {
            for (int k = 0; k < 4; k++)
            {
                for (int l = 0; l < 4; l++)
                {
                    magic[4 * k + i][4 * l + j] =
                        (int)(0.5 + magic4x4[i][j] * magicfact + (magic4x4[k][l] / 16.) * magicfact);
                }
            }
        }
    }
}
//--------------------------------------------------- Decompression

void CDetailManager::SSwingValue::lerp(const SSwingValue& A, const SSwingValue& B, float f)
{
    float fi = 1.f - f;
    amp1 = fi * A.amp1 + f * B.amp1;
    amp2 = fi * A.amp2 + f * B.amp2;
    rot1 = fi * A.rot1 + f * B.rot1;
    rot2 = fi * A.rot2 + f * B.rot2;
    speed = fi * A.speed + f * B.speed;
}
//---------------------------------------------------

//////////////////////////////////////////////////////////////////////
// Construction/Destruction
//////////////////////////////////////////////////////////////////////
// XXX stats: add to statistics
CDetailManager::CDetailManager() : xrc("detail manager")
{
    ZoneScoped;

    dtFS = nullptr;
    dtSlots = nullptr;
    soft_Geom = nullptr;
    hw_Geom = nullptr;
    hw_BatchSize = 0;
    m_time_rot_1 = 0;
    m_time_rot_2 = 0;
    m_time_pos = 0;
    m_global_time_old = 0;

    // KD: variable detail radius
    dm_size = dm_current_size;
    dm_cache_line = dm_current_cache_line;
    dm_cache1_line = dm_current_cache1_line;
    dm_cache_size = dm_current_cache_size;
    dm_fade = dm_current_fade;
    ps_r__Detail_density = ps_current_detail_density;
    ps_current_detail_height = ps_r__Detail_height;
    cache_level1 = (CacheSlot1**)xr_malloc(dm_cache1_line * sizeof(CacheSlot1*));
    for (u32 i = 0; i < dm_cache1_line; ++i)
    {
        cache_level1[i] = (CacheSlot1*)xr_malloc(dm_cache1_line * sizeof(CacheSlot1));
        for (u32 j = 0; j < dm_cache1_line; ++j)
            new (&cache_level1[i][j]) CacheSlot1();
    }
    cache = (Slot***)xr_malloc(dm_cache_line * sizeof(Slot**));
    for (u32 i = 0; i < dm_cache_line; ++i)
        cache[i] = (Slot**)xr_malloc(dm_cache_line * sizeof(Slot*));

    cache_pool = (Slot*)xr_malloc(dm_cache_size * sizeof(Slot));

    for (u32 i = 0; i < dm_cache_size; ++i)
        new (&cache_pool[i]) Slot();
    /*
    CacheSlot1 cache_level1[dm_cache1_line][dm_cache1_line];
    Slot* cache [dm_cache_line][dm_cache_line]; // grid-cache itself
    Slot cache_pool [dm_cache_size]; // just memory for slots
    */
}

CDetailManager::~CDetailManager()
{
    ZoneScoped;

    for (u32 i = 0; i < dm_cache_size; ++i)
        cache_pool[i].~Slot();
    xr_free(cache_pool);

    for (u32 i = 0; i < dm_cache_line; ++i)
        xr_free(cache[i]);
    xr_free(cache);

    for (u32 i = 0; i < dm_cache1_line; ++i)
    {
        for (u32 j = 0; j < dm_cache1_line; ++j)
            cache_level1[i][j].~CacheSlot1();
        xr_free(cache_level1[i]);
    }
    xr_free(cache_level1);
}

#ifndef _EDITOR

/*
void dump(CDetailManager::vis_list& lst)
{
    for (int i = 0; i<lst.size(); i++)
    {
        Msg("%8x / %8x / %8x",  lst[i]._M_start, lst[i]._M_finish, lst[i]._M_end_of_storage._M_data);
    }
}
*/
void CDetailManager::Load()
{
    ZoneScoped;

    // Open file stream
    if (!FS.exist("$level$", "level.details"))
    {
        dtFS = nullptr;
        return;
    }

    string_path fn;
    FS.update_path(fn, "$level$", "level.details");
    dtFS = FS.r_open(fn);

    // Header
    dtFS->r_chunk_safe(0, &dtH, sizeof(dtH));
    R_ASSERT(dtH.version() == DETAIL_VERSION);
    u32 m_count = dtH.object_count();
    objects.reserve(m_count);

    // Models
    IReader* m_fs = dtFS->open_chunk(1);
    for (u32 m_id = 0; m_id < m_count; m_id++)
    {
        CDetail* dt = xr_new<CDetail>();
        IReader* S = m_fs->open_chunk(m_id);
        dt->Load(S);
        objects.push_back(dt);
        S->close();
    }
    m_fs->close();

    // Get pointer to database (slots)
    IReader* m_slots = dtFS->open_chunk(2);
    dtSlots = (DetailSlot*)m_slots->pointer();
    m_slots->close();

    // Initialize 'vis' and 'cache'
    for (u32 i = 0; i < 3; ++i)
        m_visibles[i].resize(objects.size());
    cache_Initialize();

    // Make dither matrix
    bwdithermap(2, dither);

    // Hardware specific optimizations
    if (UseVS())
        hw_Load();
    else
        soft_Load();

    // swing desc
    // normal
    swing_desc[0].amp1 = pSettings->r_float("details", "swing_normal_amp1");
    swing_desc[0].amp2 = pSettings->r_float("details", "swing_normal_amp2");
    swing_desc[0].rot1 = pSettings->r_float("details", "swing_normal_rot1");
    swing_desc[0].rot2 = pSettings->r_float("details", "swing_normal_rot2");
    swing_desc[0].speed = pSettings->r_float("details", "swing_normal_speed");
    // fast
    swing_desc[1].amp1 = pSettings->r_float("details", "swing_fast_amp1");
    swing_desc[1].amp2 = pSettings->r_float("details", "swing_fast_amp2");
    swing_desc[1].rot1 = pSettings->r_float("details", "swing_fast_rot1");
    swing_desc[1].rot2 = pSettings->r_float("details", "swing_fast_rot2");
    swing_desc[1].speed = pSettings->r_float("details", "swing_fast_speed");
}
#endif
void CDetailManager::Unload()
{
    ZoneScoped;

    WaitMTCalc();

    if (UseVS())
        hw_Unload();
    else
        soft_Unload();

    for (CDetail* detailObject : objects)
    {
        detailObject->Unload();
        xr_delete(detailObject);
    }

    objects.clear();
    m_visibles[0].clear();
    m_visibles[1].clear();
    m_visibles[2].clear();
    FS.r_close(dtFS);
    dtSlots = nullptr;
}

void CDetailManager::ResetRuntimeCaches()
{
    ZoneScoped;

    WaitMTCalc();

    for (u32 i = 0; i < 3; ++i)
    {
        for (auto& vis : m_visibles[i])
            vis.clear();
    }

    m_time_rot_1 = 0.f;
    m_time_rot_2 = 0.f;
    m_time_pos = 0.f;
    m_global_time_old = 0.f;

    if (dtFS)
    {
        cache_task.clear();
        for (u32 i = 0; i < dm_cache_size; ++i)
        {
            cache_pool[i].frame = 0;
            cache_pool[i].type = stReady;
            for (u32 k = 0; k < dm_obj_in_slot; ++k)
            {
                cache_pool[i].G[k].r_items[0].clear();
                cache_pool[i].G[k].r_items[1].clear();
                cache_pool[i].G[k].r_items[2].clear();
            }
        }
        for (u32 z = 0; z < dm_cache1_line; ++z)
        {
            for (u32 x = 0; x < dm_cache1_line; ++x)
            {
                cache_level1[z][x].empty = 1;
                cache_level1[z][x].vis.clear();
            }
        }
        cache_Initialize();
    }
}

extern float r_ssaDISCARD;

void CDetailManager::UpdateVisibleM()
{
    ZoneScoped;

    for (int i = 0; i != 3; ++i)
        for (auto& vis : m_visibles[i])
            vis.clear();

    CFrustum View;
    View.CreateFromMatrix(RDevice().mFullTransform, FRUSTUM_P_LRTB + FRUSTUM_P_FAR);

    float fade_limit = dm_fade;
    fade_limit = fade_limit * fade_limit;
    float fade_start = 1.f;
    fade_start = fade_start * fade_start;
    float fade_range = fade_limit - fade_start;
    float r_ssaCHEAP = 16 * r_ssaDISCARD;

    // Initialize 'vis' and 'cache'
    // Collect objects for rendering
    RImplementation.BasicStats.DetailVisibility.Begin();
    for (u32 _mz = 0; _mz < dm_cache1_line; _mz++)
    {
        for (u32 _mx = 0; _mx < dm_cache1_line; _mx++)
        {
            CacheSlot1& MS = cache_level1[_mz][_mx];
            if (MS.empty)
            {
                continue;
            }
            u32 mask = 0xff;
            u32 res = View.testSAABB(MS.vis.sphere.P, MS.vis.sphere.R, MS.vis.box.data(), mask);
            if (fcvNone == res)
            {
                continue; // invisible-view frustum
            }
            // test slots

            u32 dwCC = dm_cache1_count * dm_cache1_count;

            for (u32 _i = 0; _i < dwCC; _i++)
            {
                Slot* PS = *MS.slots[_i];
                Slot& S = *PS;

                // if (_i+1<dwCC);
                //     _mm_prefetch((char*)*MS.slots[_i+1], _MM_HINT_T1);

                // if slot empty - continue
                if (S.empty)
                {
                    continue;
                }

                // if upper test = fcvPartial - test inner slots
                if (fcvPartial == res)
                {
                    u32 _mask = mask;
                    u32 _res = View.testSAABB(S.vis.sphere.P, S.vis.sphere.R, S.vis.box.data(), _mask);
                    if (fcvNone == _res)
                    {
                        continue; // invisible-view frustum
                    }
                }
#ifndef _EDITOR
                if (!RImplementation.HOM.visible(S.vis))
                {
                    continue; // invisible-occlusion
                }
#endif
                // Add to visibility structures
                if (RDevice().dwFrame > S.frame)
                {
                    // Calc fade factor (per slot)
                    float dist_sq = EYE.distance_to_sqr(S.vis.sphere.P);
                    if (dist_sq > fade_limit)
                        continue;
                    float alpha = (dist_sq < fade_start) ? 0.f : (dist_sq - fade_start) / fade_range;
                    float alpha_i = 1.f - alpha;
                    float dist_sq_rcp = 1.f / std::max(dist_sq, 1e-6f);

                    S.frame = RDevice().dwFrame;
                    for (int sp_id = 0; sp_id < dm_obj_in_slot; sp_id++)
                    {
                        SlotPart& sp = S.G[sp_id];
                        if (sp.id == DetailSlot::ID_Empty)
                            continue;

                        sp.r_items[0].clear();
                        sp.r_items[1].clear();
                        sp.r_items[2].clear();

                        float R = objects[sp.id]->bv_sphere.R;
                        float Rq_drcp = R * R * dist_sq_rcp; // reordered expression for 'ssa' calc

                        for (auto& siIT : sp.items)
                        {
                            SlotItem& Item = *siIT;
                            float scale = Item.scale_calculated = Item.scale * alpha_i;
                            float ssa = scale * scale * Rq_drcp;
                            if (ssa < r_ssaDISCARD)
                            {
                                continue;
                            }
                            u32 vis_id = 0;
                            if (ssa > r_ssaCHEAP)
                                vis_id = Item.vis_ID;

                            sp.r_items[vis_id].push_back(siIT);

                            // 2 visible[vis_id][sp.id].push_back(&Item);
                        }
                    }
                }
                for (int sp_id = 0; sp_id < dm_obj_in_slot; sp_id++)
                {
                    SlotPart& sp = S.G[sp_id];
                    if (sp.id == DetailSlot::ID_Empty)
                        continue;
                    if (!sp.r_items[0].empty())
                    {
                        m_visibles[0][sp.id].push_back({&sp.r_items[0], &S.vis.sphere});
                    }
                    if (!sp.r_items[1].empty())
                    {
                        m_visibles[1][sp.id].push_back({&sp.r_items[1], &S.vis.sphere});
                    }
                    if (!sp.r_items[2].empty())
                    {
                        m_visibles[2][sp.id].push_back({&sp.r_items[2], &S.vis.sphere});
                    }
                }
            }
        }
    }
    RImplementation.BasicStats.DetailVisibility.End();
}

bool CDetailManager::UseVS() const
{
    return HW.Caps.geometry_major >= 1 && !RImplementation.o.ffp;
}

void CDetailManager::Render(CBackend& cmd_list, const Fsphere* bounds)
{
#ifndef _EDITOR
    if (nullptr == dtFS)
        return;
    if (!RDevice().device_flags.is(rsDrawDetails))
        return;
#endif

    ZoneScoped;

    WaitMTCalc();

    RImplementation.BasicStats.DetailRender.Begin();
    RHost().ShaderConstants().m_blender_mode.w = 1.0f; //--#SM+#-- Флаг начала рендера травы [begin of grass render]

#ifndef _EDITOR
    float factor = REnv().WindStrengthFactor();
#else
    float factor = 0.3f;
#endif
    swing_current.lerp(swing_desc[0], swing_desc[1], factor);

    cmd_list.set_CullMode(CULL_NONE);
    cmd_list.set_xform_world(Fidentity);
    if (UseVS())
        hw_Render(cmd_list, bounds);
    else
        soft_Render(bounds);
    cmd_list.set_CullMode(CULL_CCW);

    RHost().ShaderConstants().m_blender_mode.w = 0.0f; //--#SM+#-- Флаг конца рендера травы [end of grass render]
    RImplementation.BasicStats.DetailRender.End();
}

void CDetailManager::WaitMTCalc()
{
    if (m_calc_task && TaskScheduler)
    {
        TaskScheduler->Wait(*m_calc_task);
        m_calc_task = nullptr;
    }
}

void CDetailManager::DispatchMTCalc()
{
    R_ASSERT1_CURE(!m_calc_task || m_calc_task->IsFinished(), { return; });

#ifndef _EDITOR
    if (nullptr == dtFS || !RDevice().device_flags.is(rsDrawDetails))
        return;
#endif
    const Fvector eye = RDevice().vCameraPosition;

    Task* const hom_task = RImplementation.ProcessHOMTask;
    m_calc_task = &TaskScheduler->AddTask(
        [this, hom_task, eye]
        {
#ifndef _EDITOR
            if (nullptr == RImplementation.Details)
                return; // possibly deleted
#endif

            ZoneScoped;

            EYE = eye;

            const int s_x = iFloor(EYE.x / dm_slot_size + .5f);
            const int s_z = iFloor(EYE.z / dm_slot_size + .5f);

            RImplementation.BasicStats.DetailCache.Begin();
            cache_Update(s_x, s_z, EYE);
            RImplementation.BasicStats.DetailCache.End();

            // Wait for HOM rasterization to finish before reading CHOM::visible() inside UpdateVisibleM().
            if (hom_task && TaskScheduler)
                TaskScheduler->Wait(*hom_task);

            UpdateVisibleM();
        });
}

[[nodiscard]] bool VerifyDetailManagerContinuousFade()
{
    struct LocalDeviceBacking
    {
        u32 dwWidth{1280u};
        u32 dwHeight{720u};
        u32 dwFrame{1u};
        u32 dwTimeGlobal{};
        u32 dwTimeContinual{};
        float fTimeDelta{};
        float fTimeGlobal{};
        bool b_is_Ready{true};
        Fvector vCameraPosition{};
        Fvector vCameraDirection{};
        Fvector vCameraTop{};
        Fvector vCameraRight{};
        Fvector vCameraPositionSaved{};
        Fvector vCameraDirectionSaved{};
        Fmatrix mView{};
        Fmatrix mInvView{};
        Fmatrix mProject{};
        Fmatrix mFullTransform{};
        Fmatrix mInvFullTransform{};
        float fFOV{67.5f};
        float fASPECT{16.0f / 9.0f};
        Flags32 device_flags{};
        DeviceMode device_mode{};
        int texture_lod{};
        float vis_distance{1.0f};
        Flags32 hud_flags{};
        bool is_rendering{};
        RenderDeviceState state{
            dwWidth,
            dwHeight,
            dwFrame,
            dwTimeGlobal,
            dwTimeContinual,
            fTimeDelta,
            fTimeGlobal,
            b_is_Ready,
            vCameraPosition,
            vCameraDirection,
            vCameraTop,
            vCameraRight,
            vCameraPositionSaved,
            vCameraDirectionSaved,
            mView,
            mInvView,
            mProject,
            mFullTransform,
            mInvFullTransform,
            fFOV,
            fASPECT,
            device_flags,
            device_mode,
            texture_lod,
            vis_distance,
            hud_flags,
            is_rendering,
        };
    };

    struct ScopedDeviceState
    {
        std::unique_ptr<LocalDeviceBacking> local_backing;
        RenderDeviceState* prev_state{g_device_state};
        ScopedDeviceState()
        {
            if (!g_device_state)
            {
                local_backing = std::make_unique<LocalDeviceBacking>();
                g_device_state = &local_backing->state;
            }
        }
        ~ScopedDeviceState() { g_device_state = prev_state; }
    } dev_guard;

    struct ScopedDiscardGuard
    {
        float prev_discard{r_ssaDISCARD};
        float prev_fade{dm_fade};
        ScopedDiscardGuard() { r_ssaDISCARD = 1e-6f; }
        ~ScopedDiscardGuard()
        {
            r_ssaDISCARD = prev_discard;
            dm_fade = prev_fade;
        }
    } discard_guard;

    RDevice().mView.build_camera_dir({0.f, 0.f, 0.f}, {0.f, 0.f, 1.f}, {0.f, 1.f, 0.f});
    RDevice().mProject.build_projection(deg2rad(67.5f), 16.f / 9.f, 0.2f, 200.f);
    RDevice().mFullTransform.mul(RDevice().mProject, RDevice().mView);

    CDetailManager dm;
    dm_fade = 47.5f;
    CDetail detail_model{};
    detail_model.bv_sphere.R = 1.0f;
    dm.objects.push_back(&detail_model);
    for (u32 i = 0; i < 3; ++i)
        dm.m_visibles[i].resize(1);

    CDetailManager::CacheSlot1& ms = dm.cache_level1[0][0];
    ms.empty = 0;
    ms.vis.sphere.set({0.f, 0.f, 20.f}, 2.f);
    ms.vis.box.set({-1.f, -1.f, 19.f}, {1.f, 1.f, 21.f});
    constexpr u32 slot_count = dm_cache1_count * dm_cache1_count;
    std::array<CDetailManager::Slot*, slot_count> slot_ptrs{};
    for (u32 i = 0; i < slot_count; ++i)
    {
        slot_ptrs[i] = &dm.cache_pool[i];
        ms.slots[i] = &slot_ptrs[i];
    }

    CDetailManager::Slot& slot = dm.cache_pool[0];
    slot.empty = 0;
    slot.frame = 0;
    slot.vis.sphere.set({0.f, 0.f, 20.f}, 1.f);
    slot.vis.box.set({-1.f, -1.f, 19.f}, {1.f, 1.f, 21.f});

    CDetailManager::SlotItem item{};
    item.scale = 1.0f;
    item.scale_calculated = 0.0f;
    item.vis_ID = 1;
    slot.G[0].id = 0;
    slot.G[0].items.push_back(&item);
    for (int i = 1; i < dm_obj_in_slot; ++i)
        slot.G[i].id = DetailSlot::ID_Empty;

    const float fade_limit = dm_fade * dm_fade;
    const float fade_start = 1.f;
    const float fade_range = fade_limit - fade_start;

    bool ok = true;
    float prev_scale = 2.0f;
    const float eye_z_steps[4] = {10.f, 5.f, 0.f, -10.f};
    for (u32 frame_idx = 1; frame_idx <= 4; ++frame_idx)
    {
        RDevice().dwFrame = frame_idx;
        dm.EYE.set(0.f, 0.f, eye_z_steps[frame_idx - 1]);
        dm.UpdateVisibleM();

        const float dist_sq = dm.EYE.distance_to_sqr(slot.vis.sphere.P);
        const float expected_alpha = 1.f - (dist_sq - fade_start) / fade_range;
        if (slot.frame != frame_idx || dm.m_visibles[1][0].empty() ||
            std::fabs(item.scale_calculated - expected_alpha) > 1e-5f || item.scale_calculated >= prev_scale)
        {
            ok = false;
            break;
        }
        prev_scale = item.scale_calculated;
    }

    if (ok)
    {
        // Outside fade_limit: slot must be excluded immediately on the next frame.
        RDevice().dwFrame = 5;
        dm.EYE.set(0.f, 0.f, -30.f);
        dm.UpdateVisibleM();
        if (!dm.m_visibles[1][0].empty())
            ok = false;
    }

    if (ok)
    {
        // Moving back inside fade_limit resumes per-frame evaluation immediately.
        RDevice().dwFrame = 6;
        dm.EYE.set(0.f, 0.f, 0.f);
        dm.UpdateVisibleM();
        if (slot.frame != 6u || dm.m_visibles[1][0].empty())
            ok = false;
    }

    slot.G[0].items.clear();
    for (u32 i = 0; i < slot_count; ++i)
        ms.slots[i] = nullptr;
    dm.objects.clear();
    return ok;
}
} // namespace xray::render::RENDER_NAMESPACE
