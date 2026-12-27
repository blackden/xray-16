#include "stdafx.h"
#include "dxRainRender.h"

#include "xrCore/Threading/ParallelFor.hpp"
#include "xrCore/Threading/TaskManager.hpp"

#include <vector>

namespace xray::render::RENDER_NAMESPACE
{
//	Warning: duplicated in rain.cpp
static const int max_desired_items = 2500;
static const float source_radius = 12.5f;
static const float source_offset = 40.f;
static const float max_distance = source_offset * 1.25f;
static const float drop_length = 5.f;
static const float drop_width = 0.30f;
// drop_angle / drop_max_* / drop_speed_* / max_particles: simulation constants, live in L3 Rain.cpp

const int particles_cache = 400;
const float particles_time = .3f;

namespace
{
struct RainStepResult
{
    bool visible{};
    bool emit_hit{};
    Fvector hit_pos{};
};

bool StepRainDropDeferred(RainState& owner, RainState::Item& one, const Fvector& vEye, const Fplane& src_plane,
                          u32 dwTimeGlobal, float dt, float source_radius, float source_offset, float max_distance,
                          bool& out_emit_hit, Fvector& out_hit_pos)
{
    out_emit_hit = false;
    if (one.dwTime_Hit < dwTimeGlobal)
    {
        out_emit_hit = true;
        out_hit_pos = one.Phit;
    }
    if (one.dwTime_Life < dwTimeGlobal)
        owner.Born(one, source_radius);
    if (one.parked())
        return false; // under static cover until its dwTime_Life: no streak

    // RenewItem(..., true) sets dwTime_Hit == dwTime_Life for real surface hits;
    // open-air items have dwTime_Hit > dwTime_Life.
    const bool has_surface_hit = (one.dwTime_Hit <= one.dwTime_Life);

    one.P.mad(one.D, one.fSpeed * dt);

    const float b_radius_wrap_sqr = _sqr(source_radius + 0.5f);
    const float sink_offset = -(max_distance - source_offset);

    Fvector wdir;
    wdir.set(one.P.x - vEye.x, 0.f, one.P.z - vEye.z);
    float wlen = wdir.square_magnitude();
    if (wlen > b_radius_wrap_sqr)
    {
        wlen = _sqrt(wlen);
        if ((one.P.y - vEye.y) < sink_offset)
        {
            one.invalidate();
            return false;
        }

        Fvector inv_dir, src_p;
        inv_dir.invert(one.D);
        wdir.div(wlen);
        one.P.mad(one.P, wdir, -(wlen + source_radius));
        Fplane plane = src_plane; // Fplane::intersectRayPoint is non-const
        if (plane.intersectRayPoint(one.P, inv_dir, src_p))
        {
            const float dist_sqr = one.P.distance_to_sqr(src_p);
            float height = max_distance;
            if (owner.RayPick(src_p, one.D, height, collide::rqtBoth))
            {
                if (_sqr(height) <= dist_sqr)
                {
                    // Wrapped position landed under a roof/cover: respawn next frame, never draw indoors.
                    one.invalidate();
                    return false;
                }
                owner.RenewItem(one, height - _sqrt(dist_sqr), TRUE);
            }
            else
            {
                owner.RenewItem(one, max_distance - _sqrt(dist_sqr), FALSE);
            }
        }
        else
        {
            one.invalidate();
            return false;
        }
    }
    else if (has_surface_hit)
    {
        Fvector past_hit;
        past_hit.sub(one.P, one.Phit);
        if (past_hit.dotproduct(one.D) >= 0.f)
        {
            // Final-frame dt pushed tip past roof/ground Phit: splash on top of Phit and skip indoor pierce.
            if (!out_emit_hit)
            {
                out_emit_hit = true;
                out_hit_pos = one.Phit;
            }
            one.invalidate();
            return false;
        }
    }

    return true;
}
} // namespace

bool StepRainDrop(RainState& owner, RainState::Item& one, const Fvector& vEye, const Fplane& src_plane,
                  u32 dwTimeGlobal, float dt, float source_radius, float source_offset, float max_distance)
{
    bool emit_hit = false;
    Fvector hit_pos{};
    const bool visible = StepRainDropDeferred(owner, one, vEye, src_plane, dwTimeGlobal, dt, source_radius,
                                              source_offset, max_distance, emit_hit, hit_pos);
    if (emit_hit)
        owner.Hit(hit_pos);
    return visible;
}

dxRainRender::dxRainRender()
{
    IReader* F = FS.r_open("$game_meshes$", "dm" DELIMITER "rain.dm");
    VERIFY3(F, "Can't open file.", "dm" DELIMITER "rain.dm");

    DM_Drop = RImplementation.model_CreateDM(F);

    //
    SH_Rain.create("effects" DELIMITER "rain", "fx" DELIMITER "fx_rain");
    hGeom_Rain.create(FVF::F_LIT, RImplementation.Vertex.Buffer(), RImplementation.QuadIB);
    hGeom_Drops.create(D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1, RImplementation.Vertex.Buffer(),
                       RImplementation.Index.Buffer());

    FS.r_close(F);
}

dxRainRender::~dxRainRender()
{
    RImplementation.model_Delete(DM_Drop);
}
void dxRainRender::Copy(IRainRender& _in)
{
    *this = *(dxRainRender*)&_in;
}

void dxRainRender::Render(RainState& owner)
{
    float factor = REnv().CurrentDesc().rain_density;
    if (factor < EPS_L)
        return;

    const u32 desired_items = iFloor(0.5f * (1.f + factor) * float(max_desired_items));

    // born _new_ if needed
    if (owner.items.size() < desired_items)
    {
        owner.items.reserve(desired_items);
        while (owner.items.size() < desired_items)
        {
            RainState::Item one;
            owner.Born(one, source_radius);
            owner.items.push_back(one);
        }
    }

    // visual
    const float factor_visual = factor / 2.f + .5f;
    const Fvector3 f_rain_color = REnv().CurrentDesc().rain_color;
    const u32 u_rain_color = color_rgba_f(f_rain_color.x, f_rain_color.y, f_rain_color.z, factor_visual);

    // build source plane
    Fplane src_plane;
    Fvector norm = {0.f, -1.f, 0.f};
    Fvector upper;
    upper.set(RDevice().vCameraPosition.x, RDevice().vCameraPosition.y + source_offset, RDevice().vCameraPosition.z);
    src_plane.build(upper, norm);

    // Step rain drops (parallelized when MT jobs are enabled; owner.Hit is deferred to main thread).
    const u32 dwTimeGlobal = RDevice().dwTimeGlobal;
    const float dt = RDevice().fTimeDelta;
    const Fvector vEye = RDevice().vCameraPosition;

    thread_local std::vector<RainStepResult> step_results;
    if (step_results.size() < desired_items)
        step_results.resize(desired_items);

    // Capture raw pointers before xr_parallel_for: `[&]` does NOT capture a thread_local variable,
    // so referencing `step_results` directly inside the lambda hits each worker's empty vector.
    RainStepResult* const results_ptr = step_results.data();
    RainState::Item* const items_ptr = owner.items.data();

    auto step_range = [&, results_ptr, items_ptr](const TaskRange<u32>& range)
    {
        for (u32 I = range.begin(); I != range.end(); ++I)
        {
            RainStepResult& res = results_ptr[I];
            res.visible = StepRainDropDeferred(owner, items_ptr[I], vEye, src_plane, dwTimeGlobal, dt, source_radius,
                                               source_offset, max_distance, res.emit_hit, res.hit_pos);
        }
    };

    bool run_parallel = false;
#ifndef DEBUG
    run_parallel = g_engine_host && g_engine_host->IsMtJobSystemEnabled() && !g_engine_host->IsDebugMode() &&
                   desired_items >= 256 && TaskScheduler && TaskScheduler->GetWorkersCount() > 1;
#endif
    if (run_parallel)
        xr_parallel_for(TaskRange<u32>(0, desired_items, 128), step_range);
    else
        step_range(TaskRange<u32>(0, desired_items));

    // Replay splash hits deterministically on the main thread (mutates particle_active/particle_idle).
    for (u32 I = 0; I < desired_items; ++I)
    {
        if (results_ptr[I].emit_hit)
            owner.Hit(results_ptr[I].hit_pos);
    }

    // perform vertex build
    u32 vOffset;
    FVF::LIT* verts = (FVF::LIT*)RImplementation.Vertex.Lock(desired_items * 4, hGeom_Rain->vb_stride, vOffset);
    FVF::LIT* start = verts;
    for (u32 I = 0; I < desired_items; I++)
    {
        if (!results_ptr[I].visible)
            continue;

        const RainState::Item& one = items_ptr[I];
        // Build line
        const Fvector& pos_head = one.P;
        Fvector pos_trail;
        pos_trail.mad(pos_head, one.D, -drop_length * factor_visual);

        // Culling
        Fvector sC, lineD;
        float sR;
        sC.sub(pos_head, pos_trail);
        lineD.normalize(sC);
        sC.mul(.5f);
        sR = sC.magnitude();
        sC.add(pos_trail);
        if (!RImplementation.ViewBase.testSphere_dirty(sC, sR))
            continue;

        static Fvector2 UV[2][4] = {{{0, 1}, {0, 0}, {1, 1}, {1, 0}}, {{1, 0}, {1, 1}, {0, 0}, {0, 1}}};

        // Everything OK - build vertices
        Fvector P, lineTop, camDir;
        camDir.sub(sC, vEye);
        camDir.normalize();
        lineTop.crossproduct(camDir, lineD);
        float w = drop_width;
        u32 s = one.uv_set;
        P.mad(pos_trail, lineTop, -w);
        verts->set(P, u_rain_color, UV[s][0].x, UV[s][0].y);
        verts++;
        P.mad(pos_trail, lineTop, w);
        verts->set(P, u_rain_color, UV[s][1].x, UV[s][1].y);
        verts++;
        P.mad(pos_head, lineTop, -w);
        verts->set(P, u_rain_color, UV[s][2].x, UV[s][2].y);
        verts++;
        P.mad(pos_head, lineTop, w);
        verts->set(P, u_rain_color, UV[s][3].x, UV[s][3].y);
        verts++;
    }
    u32 vCount = (u32)(verts - start);
    RImplementation.Vertex.Unlock(vCount, hGeom_Rain->vb_stride);

    // Render if needed
    if (vCount)
    {
        // HW.pDevice->SetRenderState	(D3DRS_CULLMODE,D3DCULL_NONE);
        RCache.set_CullMode(CULL_NONE);
        RCache.set_xform_world(Fidentity);
        RCache.set_Shader(SH_Rain);
        RCache.set_Geometry(hGeom_Rain);
        RCache.Render(D3DPT_TRIANGLELIST, vOffset, 0, vCount, 0, vCount / 2);
        // HW.pDevice->SetRenderState	(D3DRS_CULLMODE,D3DCULL_CCW);
        RCache.set_CullMode(CULL_CCW);
    }

    // Particles
    RainState::Particle* P = owner.particle_active;
    if (nullptr == P)
        return;

    {
        float dt = RDevice().fTimeDelta;
        _IndexStream& _IS = RImplementation.Index;
        RCache.set_Shader(DM_Drop->shader);

        Fmatrix mXform, mScale;
        int pcount = 0;
        u32 v_offset, i_offset;
        u32 vCount_Lock = particles_cache * DM_Drop->number_vertices;
        u32 iCount_Lock = particles_cache * DM_Drop->number_indices;
        IRender_DetailModel::fvfVertexOut* v_ptr = (IRender_DetailModel::fvfVertexOut*)RImplementation.Vertex.Lock(
            vCount_Lock, hGeom_Drops->vb_stride, v_offset);
        u16* i_ptr = _IS.Lock(iCount_Lock, i_offset);
        while (P)
        {
            RainState::Particle* next = P->next;

            // Update
            // P can be zero sometimes and it crashes
            P->time -= dt;
            if (P->time < 0)
            {
                owner.p_free(P);
                P = next;
                continue;
            }

            // Render
            if (RImplementation.ViewBase.testSphere_dirty(P->bounds.P, P->bounds.R))
            {
                // Build matrix
                float scale = P->time / particles_time;
                mScale.scale(scale, scale, scale);
                mXform.mul_43(P->mXForm, mScale);

                // XForm verts
                DM_Drop->transfer(mXform, v_ptr, u_rain_color, i_ptr, pcount * DM_Drop->number_vertices);
                v_ptr += DM_Drop->number_vertices;
                i_ptr += DM_Drop->number_indices;
                pcount++;

                if (pcount >= particles_cache)
                {
                    // flush
                    u32 dwNumPrimitives = iCount_Lock / 3;
                    RImplementation.Vertex.Unlock(vCount_Lock, hGeom_Drops->vb_stride);
                    _IS.Unlock(iCount_Lock);
                    RCache.set_Geometry(hGeom_Drops);
                    RCache.Render(D3DPT_TRIANGLELIST, v_offset, 0, vCount_Lock, i_offset, dwNumPrimitives);

                    v_ptr = (IRender_DetailModel::fvfVertexOut*)RImplementation.Vertex.Lock(
                        vCount_Lock, hGeom_Drops->vb_stride, v_offset);
                    i_ptr = _IS.Lock(iCount_Lock, i_offset);

                    pcount = 0;
                }
            }

            P = next;
        }

        // Flush if needed
        vCount_Lock = pcount * DM_Drop->number_vertices;
        iCount_Lock = pcount * DM_Drop->number_indices;
        u32 dwNumPrimitives = iCount_Lock / 3;
        RImplementation.Vertex.Unlock(vCount_Lock, hGeom_Drops->vb_stride);
        _IS.Unlock(iCount_Lock);
        if (pcount)
        {
            RCache.set_Geometry(hGeom_Drops);
            RCache.Render(D3DPT_TRIANGLELIST, v_offset, 0, vCount_Lock, i_offset, dwNumPrimitives);
        }
    }
}

const Fsphere& dxRainRender::GetDropBounds() const
{
    return DM_Drop->bv_sphere;
}
} // namespace xray::render::RENDER_NAMESPACE
