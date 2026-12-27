#include "stdafx.h"

#include "r2_R_sun_support.h"

#include "Include/xrRender/IRenderable.h"
#include "render/backend_sdl_gpu/SdlGpuBackend.hpp"
#include "shared/FBasicVisual.h"

#include <algorithm>

#if defined(USE_OGL) || defined(USE_SDL_GPU)
namespace xray::render::RENDER_NAMESPACE
{
void XRMatrixOrthoOffCenterLH(Fmatrix* pout, float l, float r, float b, float t, float zn, float zf);
void XRMatrixInverse(Fmatrix* pout, float* pdeterminant, const Fmatrix& pm);
} // namespace xray::render::RENDER_NAMESPACE
#else
#error No graphics API selected or enabled!
#endif

namespace xray::render::RENDER_NAMESPACE
{
const float tweak_rain_COP_initial_offs = 1200.f;
const float tweak_rain_ortho_xform_initial_offs = 1000.f; //. ?

//	Defined in r2_R_sun.cpp
Fvector3 wform(Fmatrix const& m, Fvector3 const& v);

//////////////////////////////////////////////////////////////////////////
// tables to calculate view-frustum bounds in world space
// note: D3D uses [0..1] range for Z
namespace rain
{
static Fvector3 corners[8] = {{-1, -1, 0},  {-1, -1, +1}, {-1, +1, +1}, {-1, +1, 0},
                              {+1, +1, +1}, {+1, +1, 0},  {+1, -1, +1}, {+1, -1, 0}};
static int facetable[6][4] = {
    {0, 3, 5, 7}, {1, 2, 3, 0}, {6, 7, 5, 4}, {4, 2, 1, 6}, {3, 2, 4, 5}, {1, 0, 7, 6},
};
} // namespace rain

void render_rain::OnDeviceCreate()
{
    if (!RainLight)
    {
        RainLight = xr_new<light>();
        // light::light() leaves the X union uninitialized; the former static RainLight was
        // zero-initialized, and draw_rain() reads X.D[0] even when calculate() was skipped.
        ZeroMemory(&RainLight->X, sizeof(RainLight->X));
    }
}

void render_rain::OnDeviceDestroy()
{
    xr_delete(RainLight);
    m_has_valid_smap = false;
    m_saved_wet_far = 0.0f;
    m_saved_rain_smapsize = 0;
}

bool render_rain::evaluate_activation(bool wet_surf_enabled, float density, bool camera_moved, float wet_far,
                                      int rain_smapsize) noexcept
{
    const bool is_raining = wet_surf_enabled && (density >= EPS_L);
    const bool params_changed = !fsimilar(m_saved_wet_far, wet_far) || (m_saved_rain_smapsize != rain_smapsize);
    if (!is_raining || params_changed)
        m_has_valid_smap = false;

    const bool active = is_raining && (!m_has_valid_smap || camera_moved);
    if (active)
    {
        m_saved_wet_far = wet_far;
        m_saved_rain_smapsize = rain_smapsize;
    }
    return active;
}

void render_rain::init()
{
    // Frame time: the game session exists (REnv() below needs it too), so the light's
    // SpatialSpace is available. CRender::create() is too early (before g_pGamePersistent).
    OnDeviceCreate();

    rain_factor = REnv().CurrentDesc().rain_density;

    const bool camera_moved = !RDevice().vCameraPositionSaved.similar(RDevice().vCameraPosition, EPS_L) ||
                              !RDevice().vCameraDirectionSaved.similar(RDevice().vCameraDirection, EPS_L);
    o.active = evaluate_activation(ps_r2_ls_flags.test(R3FLAG_DYN_WET_SURF), rain_factor, camera_moved,
                                   ps_r3_dyn_wet_surf_far, ps_r3_dyn_wet_surf_sm_res);

    if (!o.active)
        return;

    o.mt_calc_enabled = RImplementation.o.mt_calculate;
    o.mt_draw_enabled = RImplementation.o.mt_render;

    // pre-allocate context
    context_id = RImplementation.alloc_context();
    VERIFY(context_id != R_dsgraph_structure::INVALID_CONTEXT_ID);
}

//////////////////////////////////////////////////////////////////////////
void render_rain::calculate()
{
    ZoneScoped;

    // static const float	source_offset		= 40.f;

    static const float source_offset = 10000.f;
    RainLight->direction.set(0.0f, -1.0f, 0.0f);
    RainLight->position.set(RDevice().vCameraPosition.x, RDevice().vCameraPosition.y + source_offset,
                            RDevice().vCameraPosition.z);

    float fBoundingSphereRadius = 0;

    // calculate view-frustum bounds in world space
    Fmatrix ex_project, ex_full, ex_full_inverse;
    {
        const float fRainFar = ps_r3_dyn_wet_surf_far;
        ex_project.build_projection(deg2rad(RDevice().fFOV /* * RDevice().fASPECT*/), RDevice().fASPECT, VIEWPORT_NEAR,
                                    fRainFar);
        ex_full.mul(ex_project, RDevice().mView);
#if defined(USE_OGL) || defined(USE_SDL_GPU)
        XRMatrixInverse(&ex_full_inverse, nullptr, ex_full);
#else
#error No graphics API selected or enabled!
#endif

        //	Calculate view frustum were we can see dynamic rain radius
        fBoundingSphereRadius = ComputeRainBoundingSphereRadius(RDevice().fFOV, RDevice().fASPECT, fRainFar);
    }

    // Compute volume(s) - something like a frustum for infinite directional light
    // Also compute virtual light position and sector it is inside
    CFrustum cull_frustum;
    xr_vector<Fplane> cull_planes;
    Fvector3 cull_COP;
    Fmatrix cull_xform;
    {
        // Lets begin from base frustum
        Fmatrix fullxform_inv = ex_full_inverse;
#ifdef _DEBUG
        typedef DumbConvexVolume<true> t_volume;
#else
        typedef DumbConvexVolume<false> t_volume;
#endif
        t_volume hull;
        {
            hull.points.reserve(9);
            for (int p = 0; p < 8; p++)
            {
                Fvector3 xf = wform(fullxform_inv, rain::corners[p]);
                hull.points.push_back(xf);
            }
            for (int plane = 0; plane < 6; plane++)
            {
                hull.polys.push_back(t_volume::_poly());
                for (int pt = 0; pt < 4; pt++)
                    hull.polys.back().points.push_back(rain::facetable[plane][pt]);
            }
        }
        // hull.compute_caster_model	(cull_planes,fuckingsun->direction);
        hull.compute_caster_model(cull_planes, RainLight->direction);
#ifdef _DEBUG
        for (u32 it = 0; it < cull_planes.size(); it++)
            RImplementation.Target->dbg_addplane(cull_planes[it], 0xffffffff);
#endif

        // COP - 100 km away
        cull_COP.mad(RDevice().vCameraPosition, RainLight->direction, -tweak_rain_COP_initial_offs);
        cull_COP.x += fBoundingSphereRadius * RDevice().vCameraDirection.x;
        cull_COP.z += fBoundingSphereRadius * RDevice().vCameraDirection.z;

        // Create frustum for query
        cull_frustum._clear();
        for (u32 p = 0; p < cull_planes.size(); p++)
            cull_frustum._add(cull_planes[p]);

        // Create approximate ortho-xform
        // view: auto find 'up' and 'right' vectors
        Fmatrix mdir_View, mdir_Project;
        Fvector L_dir, L_up, L_right, L_pos;
        L_pos.set(RainLight->position);
        L_dir.set(RainLight->direction).normalize();
        L_right.set(1, 0, 0);
        if (_abs(L_right.dotproduct(L_dir)) > .99f)
            L_right.set(0, 0, 1);
        L_up.crossproduct(L_dir, L_right).normalize();
        L_right.crossproduct(L_up, L_dir).normalize();
        mdir_View.build_camera_dir(L_pos, L_dir, L_up);

        // projection: box
        //	Simple
        Fbox frustum_bb;
        frustum_bb.invalidate();
        for (int it = 0; it < 8; it++)
        {
            // for (int it=0; it<9; it++)	{
            Fvector xf = wform(mdir_View, hull.points[it]);
            frustum_bb.modify(xf);
        }
        Fbox& bb = frustum_bb;
        bb.grow(EPS);

        //	HACK
        //	TODO: DX11: Calculate bounding sphere for view frustum
        //	TODO: DX11: Reduce resolution.
        // bb.vMin.x = -50;
        // bb.vMax.x = 50;
        // bb.vMin.y = -50;
        // bb.vMax.y = 50;

        //	Offset RainLight position to center rain shadowmap
        Fvector3 vRectOffset = {fBoundingSphereRadius * RDevice().vCameraDirection.x, 0,
                                fBoundingSphereRadius * RDevice().vCameraDirection.z};
        bb.vMin.x = -fBoundingSphereRadius + vRectOffset.x;
        bb.vMax.x = fBoundingSphereRadius + vRectOffset.x;
        bb.vMin.y = -fBoundingSphereRadius + vRectOffset.z;
        bb.vMax.y = fBoundingSphereRadius + vRectOffset.z;

#if defined(USE_OGL) || defined(USE_SDL_GPU)
        XRMatrixOrthoOffCenterLH(&mdir_Project, bb.vMin.x, bb.vMax.x, bb.vMin.y, bb.vMax.y,
                                 bb.vMin.z - tweak_rain_ortho_xform_initial_offs,
                                 bb.vMin.z + 2 * tweak_rain_ortho_xform_initial_offs);
#else
#error No graphics API selected or enabled!
#endif

        cull_xform.mul(mdir_Project, mdir_View);

        s32 const limit = RImplementation.o.rain_smapsize;

        // build viewport xform
        float view_dim = float(limit);
        float fTexelOffs = .5f / RImplementation.o.rain_smapsize;
#if defined(USE_OGL) || defined(USE_SDL_GPU)
        Fmatrix m_viewport = {{{view_dim / 2.f, 0.0f, 0.0f, 0.0f, 0.0f, view_dim / 2.f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f,
                                0.0f, view_dim / 2.f + fTexelOffs, view_dim / 2.f + fTexelOffs, 0.0f, 1.0f}}};
        Fmatrix m_viewport_inv;
        XRMatrixInverse(&m_viewport_inv, nullptr, m_viewport);
#else
#error No graphics API selected or enabled!
#endif

        // snap view-position to pixel
        //	snap zero point to pixel
        Fvector cam_proj = wform(cull_xform, Fvector().set(0, 0, 0));
        Fvector cam_pixel = wform(m_viewport, cam_proj);
        cam_pixel.x = floorf(cam_pixel.x);
        cam_pixel.y = floorf(cam_pixel.y);
        Fvector cam_snapped = wform(m_viewport_inv, cam_pixel);
        Fvector diff;
        diff.sub(cam_snapped, cam_proj);
        Fmatrix adjust;
        adjust.translate(diff);
        cull_xform.mulA_44(adjust);

        RainLight->X.D[0].minX = 0;
        RainLight->X.D[0].maxX = limit;
        RainLight->X.D[0].minY = 0;
        RainLight->X.D[0].maxY = limit;

        // full-xform
    }

    // Begin SMAP-render
    auto& dsgraph = RImplementation.get_context(context_id);
    {
        dsgraph.o.phase = CRender::PHASE_SMAP;
        dsgraph.r_pmask(true, false);
        dsgraph.o.sector_id = RImplementation.get_largest_sector();
        dsgraph.o.traverse_all_sectors = true;
        dsgraph.o.xform = cull_xform;
        dsgraph.o.view_frustum = cull_frustum;
        dsgraph.o.view_pos = cull_COP;
        dsgraph.o.mt_calculate = o.mt_calc_enabled;

        // Fill the database
        dsgraph.build_subspace();
    }

    // Finalize & Cleanup
    RainLight->X.D[0].combine = cull_xform;
}

namespace
{
struct ScopedCullModeOverride
{
    CBackend& cmd_list;
    explicit ScopedCullModeOverride(CBackend& list, u32 mode) noexcept : cmd_list(list)
    {
        cmd_list.set_CullModeOverride(true, mode);
    }
    ~ScopedCullModeOverride() { cmd_list.set_CullModeOverride(false, CULL_NONE); }
    ScopedCullModeOverride(const ScopedCullModeOverride&) = delete;
    ScopedCullModeOverride& operator=(const ScopedCullModeOverride&) = delete;
};
} // namespace

void render_rain::render()
{
    if (o.active)
    {
        auto& dsgraph = RImplementation.get_context(context_id);
        PIX_EVENT_CTX(dsgraph.cmd_list, RAIN);

        // Always clear rt_smap_rain even when !bNormal so uninitialized depth is never sampled.
        RImplementation.Target->phase_smap_direct(dsgraph.cmd_list, RainLight, SE_SUN_RAIN_SMAP);

        const bool bNormal = !dsgraph.mapNormalPasses[0][0].empty() || !dsgraph.mapMatrixPasses[0][0].empty();
        if (bNormal)
        {
            dsgraph.cmd_list.set_xform_world(Fidentity);
            dsgraph.cmd_list.set_xform_view(Fidentity);
            dsgraph.cmd_list.set_xform_project(RainLight->X.D[0].combine);
            // Render downward-facing single-sided ceilings/overhangs into rt_smap_rain.
            ScopedCullModeOverride cull_guard(dsgraph.cmd_list, CULL_NONE);
            dsgraph.render_graph(0);
        }
        m_has_valid_smap = true;
    }
}

void render_rain::flush()
{
    if (o.active)
    {
        auto& dsgraph = RImplementation.get_context(context_id);

        dsgraph.cmd_list.submit();
        RImplementation.release_context(context_id);
    }

    if (!ps_r2_ls_flags.test(R3FLAG_DYN_WET_SURF))
        return;

    if (rain_factor < EPS_L || !RainLight || !m_has_valid_smap)
        return;

    auto& cmd_list_imm = RImplementation.get_imm_context().cmd_list;

    cmd_list_imm.Invalidate();

    // Restore XForms
    cmd_list_imm.set_xform_world(Fidentity);
    cmd_list_imm.set_xform_view(RDevice().mView);
    cmd_list_imm.set_xform_project(RDevice().mProject);

    // Accumulate
    PIX_EVENT_CTX(cmd_list_imm, RainApply);

    cmd_list_imm.set_pass_targets(RImplementation.Target->rt_Color, /*rt_Normal*/
                                  nullptr, nullptr, RImplementation.Target->rt_MSAADepth);
    RImplementation.Target->draw_rain(cmd_list_imm, *RainLight);
    RainLight->frame_render = RDevice().dwFrame;
}

float ComputeRainBoundingSphereRadius(float fov_deg, float aspect_h_over_w, float rain_far) noexcept
{
    // b^2 = 2RH, B - side edge of the pyramid, h = height
    // R = b^2 / (2 * H)
    const float H = rain_far;
    const float a = tanf(deg2rad(fov_deg) / 2.0f);
    const float c = a / std::max(aspect_h_over_w, 0.1f);
    const float b_2 = H * H * (1.0f + a * a + c * c);
    return b_2 / (2.0f * H);
}

bool VerifyRainCullOverrideAndStationaryInit()
{
    // 1. Verify CBackend cull-mode override preserves underlying state across SdlGpuState::Apply() and Invalidate().
    {
        CBackend cmd_list;
        cmd_list.Invalidate();
        cmd_list.set_CullMode(CULL_CCW);
        if (cmd_list.get_CullMode() != CULL_CCW)
            return false;

        {
            ScopedCullModeOverride guard(cmd_list, CULL_NONE);
            if (cmd_list.get_CullMode() != CULL_NONE)
                return false;

            SdlGpuState* st = SdlGpuState::Create();
            st->UpdateRenderState(D3DRS_CULLMODE, D3DCULL_CW);
            st->Apply(cmd_list);
            st->Release();

            // Active override takes precedence over SdlGpuState::Apply(), while cull_mode tracks D3DCULL_CW.
            if (cmd_list.get_CullMode() != CULL_NONE)
                return false;
        }

        // Exiting the guard reveals the latest applied cull_mode (CULL_CW), not stale pre-guard CULL_CCW.
        if (cmd_list.get_CullMode() != CULL_CW)
            return false;

        cmd_list.set_CullModeOverride(true, CULL_NONE);
        cmd_list.Invalidate();
        cmd_list.set_CullMode(CULL_CCW);
        if (cmd_list.get_CullMode() != CULL_CCW)
            return false;
    }

    // 2. Verify render_rain m_has_valid_smap stationary startup, dry->rain, cvar change, and teardown transitions.
    {
        render_rain rr;
        if (rr.m_has_valid_smap)
            return false;

        // Frame 1 stationary while raining: !m_has_valid_smap forces activation.
        if (!rr.evaluate_activation(true, 1.0f, false, 20.0f, 256))
            return false;
        rr.m_has_valid_smap = true;

        // Frame 2 stationary with same params: skip redundant SMAP pass.
        if (rr.evaluate_activation(true, 1.0f, false, 20.0f, 256))
            return false;

        // Stationary change to ps_r3_dyn_wet_surf_far: invalidates and reactivates.
        if (!rr.evaluate_activation(true, 1.0f, false, 35.0f, 256))
            return false;
        if (rr.m_has_valid_smap)
            return false;
        rr.m_has_valid_smap = true;

        // Stationary change to ps_r3_dyn_wet_surf_sm_res: invalidates and reactivates.
        if (!rr.evaluate_activation(true, 1.0f, false, 35.0f, 512))
            return false;
        rr.m_has_valid_smap = true;

        // Dry transition while stationary resets m_has_valid_smap; resuming rain while stationary reactivates.
        if (rr.evaluate_activation(true, 0.0f, false, 35.0f, 512) || rr.m_has_valid_smap)
            return false;
        if (!rr.evaluate_activation(true, 0.8f, false, 35.0f, 512))
            return false;
        rr.m_has_valid_smap = true;

        // Teardown / reset / destroy clears m_has_valid_smap.
        rr.on_teardown();
        if (rr.m_has_valid_smap)
            return false;
    }

    return true;
}
} // namespace xray::render::RENDER_NAMESPACE
