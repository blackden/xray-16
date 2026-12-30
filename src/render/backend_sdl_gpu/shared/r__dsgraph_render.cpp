#include "stdafx.h"

#include "Include/xrRender/IRenderable.h"

#include "FBasicVisual.h"
#include "SkeletonCustom.h"
#include "FLOD.h"
#include "DetailModel.h"
#include "render/backend_sdl_gpu/SdlGpuBackend.hpp"

#include <cmath>
#include <limits>
#include <vector>

extern float psHUD_FOV;

namespace xray::render::RENDER_NAMESPACE
{
using namespace R_dsgraph;

extern float r_ssaHZBvsTEX;
extern float r_ssaGLOD_start, r_ssaGLOD_end;

ICF float calcLOD(float ssa /*fDistSq*/, float /*R*/)
{
    return _sqrt(clampr((ssa - r_ssaGLOD_end) / (r_ssaGLOD_start - r_ssaGLOD_end), 0.f, 1.f));
}

template <class T> bool cmp_ssa(const T& lhs, const T& rhs)
{
    const float l_ssa = std::isnan(lhs.ssa) ? -1.f : lhs.ssa;
    const float r_ssa = std::isnan(rhs.ssa) ? -1.f : rhs.ssa;
    return l_ssa > r_ssa;
}

// Sorting by SSA and changes minimizations (strict weak ordering)
template <typename T> bool cmp_pass(const T& left, const T& right)
{
    const float l_ssa = std::isnan(left->second.ssa) ? -1.f : left->second.ssa;
    const float r_ssa = std::isnan(right->second.ssa) ? -1.f : right->second.ssa;
    if (l_ssa != r_ssa)
        return l_ssa > r_ssa;
    return left->first->less(*right->first);
}

void R_dsgraph_structure::render_graph(u32 _priority)
{
    PIX_EVENT_CTX(cmd_list, dsgraph_render_graph);
    RImplementation.BasicStats.Primitives.Begin(); // XXX: Refactor a bit later

    cmd_list.set_xform_world(Fidentity);

    // **************************************************** NORMAL
    // Perform sorting based on ScreenSpaceArea
    // Sorting by SSA and changes minimizations
    // Render several passes
    {
        ZoneScopedN("dsgraph_render_static");
        PIX_EVENT_CTX(cmd_list, dsgraph_render_static);

        for (u32 iPass = 0; iPass < SHADER_PASSES_MAX; ++iPass)
        {
            auto& map = mapNormalPasses[_priority][iPass];

            map.get_any_p(nrmPasses);
            std::sort(nrmPasses.begin(), nrmPasses.end(), cmp_pass<mapNormal_T::value_type*>);
            for (const auto& it : nrmPasses)
            {
                cmd_list.set_Pass(it->first);
                cmd_list.apply_lmaterial();

                mapNormalItems& items = it->second;
                items.ssa = 0;

                std::sort(items.begin(), items.end(), cmp_ssa<_NormalItem>);
                for (const auto& item : items)
                {
                    const float LOD = calcLOD(item.ssa, item.pVisual->vis.sphere.R);
                    // --#SM+#-- Обновляем шейдерные данные модели [update shader values for this model]
                    // RCache.hemi.c_update(item.pVisual);

                    item.pVisual->Render(cmd_list, LOD, o.phase == CRender::PHASE_SMAP);
                }
                items.clear();
            }
            nrmPasses.clear();
            map.clear();
        }
    }

    // **************************************************** MATRIX
    // Perform sorting based on ScreenSpaceArea
    // Sorting by SSA and changes minimizations
    // Render several passes
    {
        ZoneScopedN("dsgraph_render_dynamic");
        PIX_EVENT_CTX(cmd_list, dsgraph_render_dynamic);

        for (u32 iPass = 0; iPass < SHADER_PASSES_MAX; ++iPass)
        {
            auto& map = mapMatrixPasses[_priority][iPass];

            map.get_any_p(matPasses);
            std::sort(matPasses.begin(), matPasses.end(), cmp_pass<mapMatrix_T::value_type*>);
            for (const auto& it : matPasses)
            {
                cmd_list.set_Pass(it->first);

                mapMatrixItems& items = it->second;
                items.ssa = 0;

                std::sort(items.begin(), items.end(), cmp_ssa<_MatrixItem>);
                for (auto& item : items)
                {
                    cmd_list.set_xform_world(item.Matrix);
                    RImplementation.apply_object(cmd_list, item.pObject);
                    cmd_list.apply_lmaterial();

                    const float LOD = calcLOD(item.ssa, item.pVisual->vis.sphere.R);
                    // --#SM+#-- Обновляем шейдерные данные модели [update shader values for this model]
                    // RCache.hemi.c_update(item.pVisual);

                    item.pVisual->Render(cmd_list, LOD, o.phase == CRender::PHASE_SMAP);
                }
                items.clear();
            }
            matPasses.clear();
            map.clear();
        }
    }

    RImplementation.BasicStats.Primitives.End(); // XXX: Refactor a bit later
}

//////////////////////////////////////////////////////////////////////////
// Helper classes and functions

/*
Предназначен для установки режима отрисовки HUD и возврата оригинального после отрисовки.
*/
class hud_transform_helper
{
    Fmatrix Pold;
    static u32 cullMode;
    static bool isActive;

    CBackend& cmd_list;

public:
    explicit hud_transform_helper(CBackend& cmd_list_in) : cmd_list(cmd_list_in)
    {
        // Change projection
        Pold = RDevice().mProject;

        // XXX: Xottab_DUTY: custom FOV. Implement it someday
        // It should be something like this:
        // float customFOV;
        // if (isCustomFOV)
        //     customFOV = V->getVisData().obj_data->m_hud_custom_fov;
        // else
        //     customFOV = psHUD_FOV * Device.fFOV;
        //
        // Device.mProject.build_projection(deg2rad(customFOV), Device.fASPECT,
        //    VIEWPORT_NEAR, REnv().CurrentDesc().far_plane);
        //
        // Look at the function:
        // void __fastcall sorted_L1_HUD(mapSorted_Node* N)
        // In the commit:
        // https://github.com/ShokerStlk/xray-16-SWM/commit/869de0b6e74ac05990f541e006894b6fe78bd2a5#diff-4199ef700b18ce4da0e2b45dee1924d0R83

        Fmatrix prj_new;
        prj_new.build_projection(deg2rad(psHUD_FOV * RDevice().fFOV /* *RDevice().fASPECT*/), RDevice().fASPECT,
                                 HUD_VIEWPORT_NEAR, REnv().CurrentDesc().far_plane);
        cmd_list.set_xform_project(prj_new);

        RImplementation.rmNear(cmd_list);

        // preserve culling mode
        cullMode = cmd_list.get_CullMode();
        isActive = true;
    }

    ~hud_transform_helper()
    {
        RImplementation.rmNormal(cmd_list);

        // Restore projection
        cmd_list.set_xform_project(Pold);
        // restore culling mode
        cmd_list.set_CullMode(cullMode);
        isActive = false;
    }

    static void apply_custom_state(CBackend& cmd_list)
    {
        if (!isActive || !RDevice().hud_flags.test(HUD_LEFT_HANDED))
            return;

        // Change culling mode if HUD meshes were flipped
        if (cullMode != CULL_NONE)
        {
            cmd_list.set_CullMode(cullMode == CULL_CW ? CULL_CCW : CULL_CW);
        }
    }
};

u32 hud_transform_helper::cullMode = CULL_NONE;
bool hud_transform_helper::isActive = false;

template <class T> void __fastcall render_item(u32 context_id, const T& item)
{
    auto& dsgraph = RImplementation.get_context(context_id);

    dxRender_Visual* V = item.second.pVisual;
    VERIFY(V && V->shader._get());
    dsgraph.cmd_list.set_Element(item.second.se);
    dsgraph.cmd_list.set_xform_world(item.second.Matrix);
    RImplementation.apply_object(dsgraph.cmd_list, item.second.pObject);
    dsgraph.cmd_list.apply_lmaterial();
    hud_transform_helper::apply_custom_state(dsgraph.cmd_list);
    //--#SM+#-- Обновляем шейдерные данные модели [update shader values for this model]
    // RCache.hemi.c_update(V);
    V->Render(dsgraph.cmd_list, calcLOD(item.first, V->vis.sphere.R), dsgraph.o.phase == CRender::PHASE_SMAP);
}

template <class T> ICF void sort_front_to_back_render_and_clean(u32 context_id, T& vec)
{
    vec.traverse_left_right(context_id, render_item);
    vec.clear();
}

template <class T> ICF void sort_back_to_front_render_and_clean(u32 context_id, T& vec)
{
    vec.traverse_right_left(context_id, render_item);
    vec.clear();
}

//////////////////////////////////////////////////////////////////////////
// HUD render
void R_dsgraph_structure::render_hud()
{
    ZoneScoped;
    PIX_EVENT_CTX(cmd_list, dsgraph_render_hud);

    if (!mapHUD.empty())
    {
        hud_transform_helper helper{cmd_list};
        sort_front_to_back_render_and_clean(context_id, mapHUD);
    }

#if RENDER == R_R1
    if (RHost().HUD() && RHost().HUD()->RenderActiveItemUIQuery())
        render_hud_ui(); // hud ui
#endif
}

void R_dsgraph_structure::render_hud_ui()
{
    ZoneScoped;
    IRenderHud* levelHud = RHost().HUD();
    VERIFY(levelHud && levelHud->RenderActiveItemUIQuery());

    PIX_EVENT_CTX(cmd_list, dsgraph_render_hud_ui);

    hud_transform_helper helper{cmd_list};

#if RENDER != R_R1
    // Targets, use accumulator for temporary storage
    const ref_rt rt_null;
    cmd_list.set_RT(0, 1);
    cmd_list.set_RT(0, 2);
    auto zb = RImplementation.Target->rt_Base_Depth;

#if (RENDER == R_R3) || (RENDER == R_R4) || (RENDER == R_GL)
    if (RImplementation.o.msaa)
        zb = RImplementation.Target->rt_MSAADepth;
#endif

    RImplementation.Target->u_setrt(cmd_list,
                                    RImplementation.o.albedo_wo ? RImplementation.Target->rt_Accumulator
                                                                : RImplementation.Target->rt_Color,
                                    rt_null, rt_null, zb);
#endif // RENDER!=R_R1

    levelHud->RenderActiveItemUI();
}

//////////////////////////////////////////////////////////////////////////
// strict-sorted render
void R_dsgraph_structure::render_sorted()
{
    ZoneScoped;
    PIX_EVENT_CTX(cmd_list, dsgraph_render_sorted);

    sort_back_to_front_render_and_clean(context_id, mapSorted);

    if (!mapHUDSorted.empty())
    {
        hud_transform_helper helper{cmd_list};
        sort_back_to_front_render_and_clean(context_id, mapHUDSorted);
    }
}

//////////////////////////////////////////////////////////////////////////
// strict-sorted render
void R_dsgraph_structure::render_emissive()
{
#if RENDER != R_R1
    ZoneScoped;
    PIX_EVENT_CTX(cmd_list, dsgraph_render_emissive);

    sort_front_to_back_render_and_clean(context_id, mapEmissive);

    if (!mapHUDEmissive.empty())
    {
        hud_transform_helper helper{cmd_list};
        sort_front_to_back_render_and_clean(context_id, mapHUDEmissive);
    }
#endif
}

//////////////////////////////////////////////////////////////////////////
// strict-sorted render
void R_dsgraph_structure::render_wmarks()
{
#if RENDER != R_R1
    ZoneScoped;
    PIX_EVENT(dsgraph_render_wmarks);

    sort_front_to_back_render_and_clean(context_id, mapWmark);
#endif
}

//////////////////////////////////////////////////////////////////////////
// strict-sorted render
void R_dsgraph_structure::render_distort()
{
    ZoneScoped;
    PIX_EVENT(dsgraph_render_distort);

    sort_back_to_front_render_and_clean(context_id, mapDistort);
}

void R_dsgraph_structure::render_R1_box(IRender_Sector::sector_id_t sector_id, Fbox& BB, int sh)
{
    VERIFY(sector_id != IRender_Sector::INVALID_SECTOR_ID);
    auto* S = Sectors[sector_id];

    PIX_EVENT(dsgraph_render_R1_box);

    lstVisuals.clear();
    lstVisuals.push_back(((CSector*)S)->root());

    for (size_t test = 0; test < lstVisuals.size(); ++test)
    {
        dxRender_Visual* V = lstVisuals[test];

        // Visual is 100% visible - simply add it
        switch (V->Type)
        {
        case MT_HIERRARHY:
        {
            // Add all children
            FHierrarhyVisual* pV = (FHierrarhyVisual*)V;
            for (auto& i : pV->children)
            {
                dxRender_Visual* T = i;
                if (BB.intersect(T->vis.box))
                    lstVisuals.push_back(T);
            }
        }
        break;
        case MT_SKELETON_ANIM:
        case MT_SKELETON_RIGID:
        {
            // Add all children	(s)
            CKinematics* pV = (CKinematics*)V;
            pV->CalculateBones(TRUE);
            for (auto& i : pV->children)
            {
                dxRender_Visual* T = i;
                if (BB.intersect(T->vis.box))
                    lstVisuals.push_back(T);
            }
        }
        break;
        case MT_LOD:
        {
            FLOD* pV = (FLOD*)V;
            for (auto& i : pV->children)
            {
                dxRender_Visual* T = i;
                if (BB.intersect(T->vis.box))
                    lstVisuals.push_back(T);
            }
        }
        break;
        default:
        {
            // Renderable visual
            ShaderElement* E2 = V->shader->E[sh]._get();
            if (E2 && !(E2->flags.bDistort))
            {
                for (u32 pass = 0; pass < E2->passes.size(); pass++)
                {
                    cmd_list.set_Element(E2, pass);
                    V->Render(cmd_list, -1.f, o.phase == CRender::PHASE_SMAP);
                }
            }
        }
        break;
        }
    }
}

bool VerifyDsgraphPassSortStrictWeakOrdering()
{
    struct ScopedNullResources
    {
        CResourceManager* saved{nullptr};
        ScopedNullResources() : saved(RImplementation.Resources) { RImplementation.Resources = nullptr; }
        ~ScopedNullResources() { RImplementation.Resources = saved; }
    } guard;

    constexpr size_t kPassCount = 48;
    std::vector<ref_state> states;
    states.reserve(kPassCount);
    for (size_t i = 0; i < kPassCount; ++i)
        states.emplace_back(xr_new<SState>());

    std::vector<ref_constant_list> clists;
    clists.reserve(4);
    for (size_t i = 0; i < 4; ++i)
        clists.emplace_back(xr_new<SConstantList>());

    std::vector<ref_pass> passes;
    passes.reserve(kPassCount);
    for (size_t i = 0; i < kPassCount; ++i)
    {
        ref_pass p(xr_new<SPass>());
        if (i >= 36 && i <= 39)
        {
            // Distinct SPass* addresses with identical fields (equal(*passes[0]) == true)
            p->state = states[0];
            p->C = clists[0];
        }
        else
        {
            p->state = states[i];
            p->C = clists[i % clists.size()];
        }
        passes.push_back(p);
    }

    // SPass::less equivalence class must match SPass::equal 1-to-1.
    for (size_t i = 0; i < kPassCount; ++i)
    {
        for (size_t j = 0; j < kPassCount; ++j)
        {
            const bool less_equiv = !passes[i]->less(*passes[j]) && !passes[j]->less(*passes[i]);
            if (less_equiv != passes[i]->equal(*passes[j]))
                return false;
        }
    }

    {
        mapNormal_T map;
        const float qnan = std::numeric_limits<float>::quiet_NaN();
        for (size_t i = 0; i < kPassCount; ++i)
        {
            auto* node = map.insert(passes[i]._get());
            float ssa = 10.0f;
            if (i == 37)
                ssa = 2.0f;
            else if (i == 39 || i == 44 || i == 47)
                ssa = qnan;
            else if (i == 40 || i == 46)
                ssa = 5.0f;
            else if (i == 41)
                ssa = 100.0f;
            else if (i == 42)
                ssa = +0.0f;
            else if (i == 43)
                ssa = -0.0f;
            node->second.ssa = ssa;
        }

        xr_vector<mapNormal_T::value_type*> nrmPasses;
        map.get_any_p(nrmPasses);
        if (nrmPasses.size() != kPassCount)
            return false;

        using NodePtr = mapNormal_T::value_type*;
        const auto check_swo_axioms = [](const xr_vector<NodePtr>& items) -> bool
        {
            const size_t n = items.size();
            for (size_t i = 0; i < n; ++i)
            {
                if (cmp_pass<NodePtr>(items[i], items[i]))
                    return false;
                for (size_t j = 0; j < n; ++j)
                {
                    const bool ij = cmp_pass<NodePtr>(items[i], items[j]);
                    const bool ji = cmp_pass<NodePtr>(items[j], items[i]);
                    if (ij && ji)
                        return false;
                    const bool eq_ij = !ij && !ji;
                    for (size_t k = 0; k < n; ++k)
                    {
                        const bool jk = cmp_pass<NodePtr>(items[j], items[k]);
                        const bool ik = cmp_pass<NodePtr>(items[i], items[k]);
                        if (ij && jk && !ik)
                            return false;
                        const bool eq_jk = !jk && !cmp_pass<NodePtr>(items[k], items[j]);
                        const bool eq_ik = !ik && !cmp_pass<NodePtr>(items[k], items[i]);
                        if (eq_ij && eq_jk && !eq_ik)
                            return false;
                    }
                }
            }
            return true;
        };

        const auto check_sorted_non_neg = [](const xr_vector<NodePtr>& items) -> bool
        {
            if (items.size() != kPassCount)
                return false;
            bool seen_nan = false;
            for (size_t i = 0; i < items.size(); ++i)
            {
                const bool is_nan = std::isnan(items[i]->second.ssa);
                if (is_nan)
                    seen_nan = true;
                else if (seen_nan)
                    return false;
                if (i + 1 < items.size() && cmp_pass<NodePtr>(items[i + 1], items[i]))
                    return false;
            }
            return true;
        };

        if (!check_swo_axioms(nrmPasses))
            return false;

        // 1. Mixed values (100, 10, 5, 2, +0, -0, NaN, duplicate SPass::equal with equal and distinct ssa).
        std::sort(nrmPasses.begin(), nrmPasses.end(), cmp_pass<NodePtr>);
        if (!check_sorted_non_neg(nrmPasses))
            return false;

        // 2. Deterministic LCG shuffles across 8 iterations.
        u32 rng = 0xC0FFEE12u;
        for (int iter = 0; iter < 8; ++iter)
        {
            for (size_t i = nrmPasses.size(); i > 1; --i)
            {
                rng = rng * 1664525u + 1013904223u;
                std::swap(nrmPasses[i - 1], nrmPasses[rng % i]);
            }
            std::sort(nrmPasses.begin(), nrmPasses.end(), cmp_pass<NodePtr>);
            if (!check_sorted_non_neg(nrmPasses))
                return false;
        }

        // 3. All 48 distinct passes sharing equal ssa = 10.0f (exceeds libstdc++ _S_threshold = 16).
        for (auto* node : nrmPasses)
            node->second.ssa = 10.0f;
        std::sort(nrmPasses.begin(), nrmPasses.end(), cmp_pass<NodePtr>);
        if (!check_sorted_non_neg(nrmPasses))
            return false;

        // 4. Adversarial pivot pattern: front = 5.0f, remaining 47 entries = 10.0f (pivot == *(last - 1)).
        nrmPasses[0]->second.ssa = 5.0f;
        for (size_t i = 1; i < nrmPasses.size(); ++i)
            nrmPasses[i]->second.ssa = 10.0f;
        std::sort(nrmPasses.begin(), nrmPasses.end(), cmp_pass<NodePtr>);
        if (!check_sorted_non_neg(nrmPasses))
            return false;
        if (nrmPasses.back()->second.ssa != 5.0f)
            return false;

        // 5. Verify cmp_ssa<_NormalItem> with NaN, -0.0f, +0.0f, equal ties, and >= 32 elements.
        xr_vector<_NormalItem> ssa_items(32);
        for (size_t i = 0; i < ssa_items.size(); ++i)
        {
            ssa_items[i].pVisual = nullptr;
            if (i % 7 == 0)
                ssa_items[i].ssa = qnan;
            else if (i % 5 == 0)
                ssa_items[i].ssa = -0.0f;
            else if (i % 3 == 0)
                ssa_items[i].ssa = +0.0f;
            else if (i % 2 == 0)
                ssa_items[i].ssa = 10.0f;
            else
                ssa_items[i].ssa = 5.0f;
        }
        for (size_t i = 0; i < ssa_items.size(); ++i)
        {
            if (cmp_ssa<_NormalItem>(ssa_items[i], ssa_items[i]))
                return false;
            for (size_t j = 0; j < ssa_items.size(); ++j)
            {
                if (cmp_ssa<_NormalItem>(ssa_items[i], ssa_items[j]) &&
                    cmp_ssa<_NormalItem>(ssa_items[j], ssa_items[i]))
                    return false;
            }
        }
        std::sort(ssa_items.begin(), ssa_items.end(), cmp_ssa<_NormalItem>);
        bool seen_ssa_nan = false;
        for (size_t i = 0; i < ssa_items.size(); ++i)
        {
            if (std::isnan(ssa_items[i].ssa))
                seen_ssa_nan = true;
            else if (seen_ssa_nan)
                return false;
            if (i + 1 < ssa_items.size() && cmp_ssa<_NormalItem>(ssa_items[i + 1], ssa_items[i]))
                return false;
        }
    }

    return true;
}

bool VerifyL2RenderAudit()
{
    struct ScopedNullResources
    {
        CResourceManager* saved{nullptr};
        ScopedNullResources() : saved(RImplementation.Resources) { RImplementation.Resources = nullptr; }
        ~ScopedNullResources() { RImplementation.Resources = saved; }
    } guard;

    struct ScopedDeviceState
    {
        u32 dwWidth{640};
        u32 dwHeight{480};
        u32 dwFrame{1};
        u32 dwTimeGlobal{1};
        u32 dwTimeContinual{1};
        float fTimeDelta{0.016f};
        float fTimeGlobal{1.f};
        bool b_is_Ready{true};
        Fvector vCameraPosition{};
        Fvector vCameraDirection{0.f, 0.f, 1.f};
        Fvector vCameraTop{0.f, 1.f, 0.f};
        Fvector vCameraRight{1.f, 0.f, 0.f};
        Fvector vCameraPositionSaved{};
        Fvector vCameraDirectionSaved{0.f, 0.f, 1.f};
        Fmatrix mView{Fidentity};
        Fmatrix mInvView{Fidentity};
        Fmatrix mProject{Fidentity};
        Fmatrix mFullTransform{Fidentity};
        Fmatrix mInvFullTransform{Fidentity};
        float fFOV{67.5f};
        float fASPECT{1.333f};
        Flags32 device_flags{};
        DeviceMode device_mode{};
        int texture_lod{0};
        float vis_distance{1.f};
        Flags32 hud_flags{};
        bool is_rendering{false};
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
        RenderDeviceState* saved{nullptr};
        ScopedDeviceState() : saved(g_device_state) { g_device_state = &state; }
        ~ScopedDeviceState() { g_device_state = saved; }
    } dev_guard;

    const float qnan = std::numeric_limits<float>::quiet_NaN();

    // 1. light_Package::sort() with NaN ranges, -0.0f/+0.0f, pending/non-pending across 32 lights.
    {
        ISpatial_DB spatial_db("l2_audit");
        xr_vector<std::unique_ptr<light>> owned_lights;
        light_Package pkg;
        for (u32 i = 0; i < 32; ++i)
        {
            auto l = std::make_unique<light>(spatial_db);
            l->vis.pending = (i % 3 == 0);
            l->vis.query_order = (i * 7u) % 19u;
            if (i % 5 == 0)
                l->range = qnan;
            else if (i % 4 == 0)
                l->range = -0.0f;
            else if (i % 2 == 0)
                l->range = +0.0f;
            else
                l->range = static_cast<float>(i) + 1.0f;
            pkg.v_point.push_back(l.get());
            pkg.v_spot.push_back(l.get());
            pkg.v_shadowed.push_back(l.get());
            owned_lights.push_back(std::move(l));
        }
        pkg.sort();

        auto check_light_vec = [](const xr_vector<light*>& vec) -> bool
        {
            if (vec.size() != 32)
                return false;
            bool seen_pending = false;
            bool seen_nan_non_pending = false;
            for (size_t i = 0; i < vec.size(); ++i)
            {
                const light* cur = vec[i];
                if (cur->vis.pending)
                {
                    seen_pending = true;
                }
                else
                {
                    if (seen_pending)
                        return false;
                    if (std::isnan(cur->range))
                        seen_nan_non_pending = true;
                    else if (seen_nan_non_pending)
                        return false;
                }
                if (i + 1 < vec.size())
                {
                    const light* nxt = vec[i + 1];
                    if (!cur->vis.pending && !nxt->vis.pending && !std::isnan(cur->range) && !std::isnan(nxt->range) &&
                        cur->range < nxt->range)
                        return false;
                    if (cur->vis.pending && nxt->vis.pending && cur->vis.query_order < nxt->vis.query_order)
                        return false;
                }
            }
            return true;
        };

        if (!check_light_vec(pkg.v_point) || !check_light_vec(pkg.v_spot) || !check_light_vec(pkg.v_shadowed))
            return false;
    }

    // 2. CKinematics default ctor -> LL_BoneID(nullptr/empty) -> Release() -> ~CKinematics() without Load().
    {
        CKinematics kin;
        if (kin.LL_BoneID(static_cast<LPCSTR>(nullptr)) != BI_NONE)
            return false;
        if (kin.LL_BoneID(shared_str{}) != BI_NONE)
            return false;
        kin.Release();
    }

    // 3. CDetail default ctor -> Unload() -> ~CDetail() without Load(), plus SGeometry & CROS_impl defaults.
    {
        CDetail detail;
        if (detail.vertices != nullptr || detail.indices != nullptr)
            return false;
        detail.Unload();
        if (detail.vertices != nullptr || detail.indices != nullptr)
            return false;

        SGeometry geom;
        if (geom.vb_stride != 0u)
            return false;

        CROS_impl ros;
        if (ros.dwFrameSmooth != u32(-1) || ros.shadow_gen_frame != u32(-1))
            return false;
        for (int f = 0; f < CROS_impl::NUM_FACES; ++f)
        {
            if (ros.get_luminocity_hemi_cube()[f] != 0.0f)
                return false;
        }
    }

    // 4. shared_str pointer-table sort + lower_bound via std::less<>{}.
    {
        xr_vector<std::pair<shared_str, u16>> bone_map_p;
        for (u16 i = 0; i < 32; ++i)
        {
            string32 buf;
            xr_sprintf(buf, "l2_audit_bone_%02u", static_cast<unsigned>(i));
            bone_map_p.emplace_back(shared_str(buf), i);
        }
        std::sort(bone_map_p.begin(), bone_map_p.end(),
                  [](const auto& a, const auto& b) { return std::less<>{}(a.first._get(), b.first._get()); });
        for (u16 i = 0; i < 32; ++i)
        {
            string32 buf;
            xr_sprintf(buf, "l2_audit_bone_%02u", static_cast<unsigned>(i));
            shared_str key(buf);
            const auto it =
                std::lower_bound(bone_map_p.begin(), bone_map_p.end(), key, [](const auto& n, const shared_str& k)
                                 { return std::less<>{}(n.first._get(), k._get()); });
            if (it == bone_map_p.end() || it->first._get() != key._get() || it->second != i)
                return false;
        }
    }

    return true;
}
} // namespace xray::render::RENDER_NAMESPACE
