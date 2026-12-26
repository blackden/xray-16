#include "stdafx.h"

#include "Rain.h"
#include "IGame_Persistent.h"
#include "Environment.h"

#ifdef _EDITOR
#include "ui_toolscustom.h"
#else
#include "Render.h"
#include "IGame_Level.h"
#include "cdb/xr_area.h"
#include "xr_object.h"
#include "xrCore/Threading/ParallelFor.hpp"
#include "xrCore/Threading/TaskManager.hpp"

#include <atomic>
#endif

// Warning: duplicated in dxRainRender
// static const int max_desired_items = 2500;
// static const float source_radius = 12.5f;
static const float source_offset = 40.f;
static const float max_distance = source_offset * 1.25f;
// static const float sink_offset = -(max_distance - source_offset);
// static const float drop_length = 5.f;
// static const float drop_width = 0.30f;
static const float drop_angle = 3.0f;
static const float drop_max_angle = deg2rad(10.f);
static const float drop_max_wind_vel = 20.0f;
static const float drop_speed_min = 40.f;
static const float drop_speed_max = 80.f;

const int max_particles = 1000;
// const int particles_cache = 400;
const float particles_time = .3f;

//////////////////////////////////////////////////////////////////////
// Construction/Destruction
//////////////////////////////////////////////////////////////////////

CEffect_Rain::CEffect_Rain()
{
    state = stIdle;

    snd_Ambient.create("ambient" DELIMITER "rain", st_Effect, sg_Undefined);

    p_create();
}

CEffect_Rain::~CEffect_Rain()
{
    snd_Ambient.destroy();

    // Cleanup
    p_destroy();
}

namespace
{
// Indoor gate of one spawn point: the drop is born source_offset above the camera, so the cover
// test starts just above camera height, where the drop path crosses it, and runs back up the path
// to the spawn point. Any static ceiling, roof or awning above the camera height on that path
// rejects the drop.
constexpr float spawn_cover_lift = 0.1f;

// Camera sky probe: straight up plus four rays tilted 15 degrees (E, W, N, S).
// CObjectSpace::RayTest VERIFYs |dir| == 1 within EPS (1e-5): sin/cos(15 deg) must be exact
// (4-digit 0.2588/0.9659 give |dir| = 0.99997 and assert); OnFrame() also renormalizes.
constexpr float sky_probe_range = 80.f;
constexpr u32 sky_probe_count = static_cast<u32>(CEffect_Rain::SkyProbeCount);
constexpr float sky_probe_sin = 0.258819045f; // sin(15 deg)
constexpr float sky_probe_cos = 0.965925826f; // cos(15 deg)
const Fvector sky_probe_dirs[sky_probe_count] = {
    {0.f, 1.f, 0.f},
    {sky_probe_sin, sky_probe_cos, 0.f},
    {-sky_probe_sin, sky_probe_cos, 0.f},
    {0.f, sky_probe_cos, sky_probe_sin},
    {0.f, sky_probe_cos, -sky_probe_sin},
};

// Ambient rain stays audible under cover, only dimmed: the ray probe is close to binary.
constexpr float covered_volume_floor = 0.3f;
} // namespace

// Born: pick a spawn point for one rain streak. Spawn points under static cover are rejected
// per point (not per camera): rain over open sky stays visible through a door or past an awning
// edge while the camera itself is under a roof.
bool CEffect_Rain::Born(Item& dest, float radius)
{
    ZoneScoped;

    ++m_dbg_born_attempts;   // per frame (reset in OnFrame)
    ++m_debug.born_attempts; // since ResetDebugCounters() (Weather Gate panel)

    Fvector axis;
    axis.set(0, -1, 0);
    float gust = g_pGamePersistent->Environment().wind_strength_factor / 10.f;
    float k = g_pGamePersistent->Environment().CurrentEnv.wind_velocity * gust / drop_max_wind_vel;
    clamp(k, 0.f, 1.f);
    float pitch = drop_max_angle * k - PI_DIV_2;
    axis.setHP(g_pGamePersistent->Environment().CurrentEnv.wind_direction, pitch);

    Fvector& view = xray::engine::GetDevice().vCameraPosition;
    float angle = ::Random.randF(0, PI_MUL_2);
    float dist = ::Random.randF();
    dist = _sqrt(dist) * radius;
    float x = dist * _cos(angle);
    float z = dist * _sin(angle);
    dest.D.random_dir(axis, deg2rad(drop_angle));
    dest.P.set(x + view.x - dest.D.x * source_offset, source_offset + view.y, z + view.z - dest.D.z * source_offset);
    // dest.P.set (x+view.x,height+view.y,z+view.z);
    dest.fSpeed = ::Random.randF(drop_speed_min, drop_speed_max);

#ifndef _EDITOR
    if (xray::engine::GetGameLevel())
    {
        // dest.D points down (pitch near -90 deg, wind tilt <= 13 deg): the path reaches
        // view.y + spawn_cover_lift after `path` metres. Without wind this is the vertical
        // column at (dest.P.x, dest.P.z) from view.y + 0.1 up to dest.P.y.
        const float fall = _max(-dest.D.y, 0.1f);
        const float path = (source_offset - spawn_cover_lift) / fall;
        Fvector start, back;
        start.mad(dest.P, dest.D, path);
        back.invert(dest.D);
        back.normalize_safe(); // RayTest VERIFYs a unit direction
        collide::ray_cache cache;
        IGameObject* E = xray::engine::GetGameLevel()->CurrentViewEntity();
        if (xray::engine::GetGameLevel()->ObjectSpace.RayTest(start, back, path, collide::rqtStatic, &cache, E))
        {
            ++m_dbg_born_rejected;   // per frame (reset in OnFrame)
            ++m_debug.born_rejected; // since ResetDebugCounters() (Weather Gate panel)
            // Park the item for 150-300 ms instead of retrying next frame: indoors nearly every
            // spawn point is covered, and up to 2500 items would be raycast again every frame.
            // A parked item is neither drawn nor splashed (dxRainRender skips parked()).
            dest.Phit.set(dest.P);
            dest.uv_set = 0;
            dest.park(xray::engine::GetDevice().dwTimeGlobal + ::Random.randI(150, 300));
            return false;
        }
    }
#endif

    PickAndRenew(*this, dest, max_distance);
    return true;
}

void CEffect_Rain::PickAndRenew(xray::render::RainState& state, Item& dest, float max_dist)
{
    float height = max_dist;
    const bool hit = state.RayPick(dest.P, dest.D, height, collide::rqtBoth);
    state.RenewItem(dest, height, hit);
}

bool CEffect_Rain::RayPick(const Fvector& s, const Fvector& d, float& range, collide::rq_target tgt)
{
    ZoneScoped;

    bool bRes = true;
#ifdef _EDITOR
    Tools->RayPick(s, d, range);
#else
    collide::rq_result RQ;
    IGameObject* E = xray::engine::GetGameLevel()->CurrentViewEntity();
    bRes = xray::engine::GetGameLevel()->ObjectSpace.RayPick(s, d, range, tgt, RQ, E);
    if (bRes)
        range = RQ.range;
#endif
    return bRes;
}

void CEffect_Rain::RenewItem(Item& dest, float height, bool bHit)
{
    dest.uv_set = Random.randI(2);
    if (bHit)
    {
        dest.dwTime_Life = xray::engine::GetDevice().dwTimeGlobal + iFloor(1000.f * height / dest.fSpeed) -
                           xray::engine::GetDevice().dwTimeDelta;
        dest.dwTime_Hit = xray::engine::GetDevice().dwTimeGlobal + iFloor(1000.f * height / dest.fSpeed) -
                          xray::engine::GetDevice().dwTimeDelta;
        dest.Phit.mad(dest.P, dest.D, height);
    }
    else
    {
        dest.dwTime_Life = xray::engine::GetDevice().dwTimeGlobal + iFloor(1000.f * height / dest.fSpeed) -
                           xray::engine::GetDevice().dwTimeDelta;
        dest.dwTime_Hit = xray::engine::GetDevice().dwTimeGlobal + iFloor(2 * 1000.f * height / dest.fSpeed) -
                          xray::engine::GetDevice().dwTimeDelta;
        dest.Phit.set(dest.P);
    }
}

void CEffect_Rain::OnFrame()
{
    ZoneScoped;

    m_dbg_born_attempts = 0;
    m_dbg_born_rejected = 0;

#ifndef _EDITOR
    if (!xray::engine::GetGameLevel())
        return;
#endif

    // Parse states
    float factor = g_pGamePersistent->Environment().CurrentEnv.rain_density;
#ifndef _EDITOR
    // Sky visibility: fraction of upward static rays from the camera that reach open sky. The old
    // source, the view entity's hemi cube, includes dynamic point lights (LightTrack), so lit
    // interiors read as "open" and indoor rain audio never faded.
    if (IGameObject* E = xray::engine::GetGameLevel()->CurrentViewEntity())
    {
        const Fvector& cam = xray::engine::GetDevice().vCameraPosition;
        std::atomic<u32> open{0};
        auto evalProbe = [&](u32 idx)
        {
            const Fvector dir = Fvector().normalize(sky_probe_dirs[idx]); // RayTest VERIFYs a unit direction
            if (!xray::engine::GetGameLevel()->ObjectSpace.RayTest(cam, dir, sky_probe_range, collide::rqtStatic,
                                                                   &m_sky_probe_caches[idx], E))
                open.fetch_add(1, std::memory_order_relaxed);
        };
        if (xray::engine::GetDevice().IsMtJobSystemEnabled() && TaskScheduler && TaskScheduler->GetWorkersCount() > 1)
        {
            xr_parallel_for(TaskRange<u32>(0, sky_probe_count, 1),
                            [&](const TaskRange<u32>& range)
                            {
                                for (u32 idx = range.begin(); idx != range.end(); ++idx)
                                    evalProbe(idx);
                            });
        }
        else
        {
            for (u32 idx = 0; idx < sky_probe_count; ++idx)
                evalProbe(idx);
        }
        const float target = float(open.load(std::memory_order_relaxed)) / float(sky_probe_count);
        float t = xray::engine::GetDevice().fTimeDelta;
        clamp(t, 0.001f, 1.0f);
        m_hemi_factor = m_hemi_factor * (1.0f - t) + target * t;
    }
#endif
    m_debug.hemi_visibility = m_hemi_factor;
    m_debug.working = state == stWorking && factor >= EPS_L;

    switch (state)
    {
    case stIdle:
        if (factor < EPS_L)
            return;
        state = stWorking;
        m_debug.working = true;
        snd_Ambient.play(0, sm_Looped);
        snd_Ambient.set_position(Fvector().set(0, 0, 0));
        snd_Ambient.set_range(source_offset, source_offset * 2.f);
        break;
    case stWorking:
        if (factor < EPS_L)
        {
            state = stIdle;
            snd_Ambient.stop();
            return;
        }
        break;
    }

    // ambient sound
    if (snd_Ambient._feedback())
    {
        // Fvector sndP;
        // sndP.mad (Device.vCameraPosition,Fvector().set(0,1,0),source_offset);
        // snd_Ambient.set_position(sndP);
        snd_Ambient.set_volume(_max(0.1f, factor) * _max(covered_volume_floor, m_hemi_factor));
    }
}

void CEffect_Rain::Render()
{
#ifndef _EDITOR
    if (!xray::engine::GetGameLevel())
        return;
#endif

    m_pRender->Render(*this);
}

// startup _new_ particle system
void CEffect_Rain::Hit(Fvector& pos)
{
    if (0 != ::Random.randI(2))
        return;
    Particle* P = p_allocate();
    if (0 == P)
        return;

    const Fsphere& bv_sphere = m_pRender->GetDropBounds();

    P->time = particles_time;
    P->mXForm.rotateY(::Random.randF(PI_MUL_2));
    P->mXForm.translate_over(pos);
    P->mXForm.transform_tiny(P->bounds.P, bv_sphere.P);
    P->bounds.R = bv_sphere.R;
}

// initialize particles pool
void CEffect_Rain::p_create()
{
    // pool
    particle_pool.resize(max_particles);
    for (size_t it = 0; it < particle_pool.size(); it++)
    {
        Particle& P = particle_pool[it];
        P.prev = it ? (&particle_pool[it - 1]) : 0;
        P.next = (it < (particle_pool.size() - 1)) ? (&particle_pool[it + 1]) : 0;
    }

    // active and idle lists
    particle_active = 0;
    particle_idle = &particle_pool.front();
}

// destroy particles pool
void CEffect_Rain::p_destroy()
{
    // active and idle lists
    particle_active = 0;
    particle_idle = 0;

    // pool
    particle_pool.clear();
}

// _delete_ node from _list_
void CEffect_Rain::p_remove(Particle* P, Particle*& LST)
{
    VERIFY(P);
    Particle* prev = P->prev;
    P->prev = NULL;
    Particle* next = P->next;
    P->next = NULL;
    if (prev)
        prev->next = next;
    if (next)
        next->prev = prev;
    if (LST == P)
        LST = next;
}

// insert node at the top of the head
void CEffect_Rain::p_insert(Particle* P, Particle*& LST)
{
    VERIFY(P);
    P->prev = 0;
    P->next = LST;
    if (LST)
        LST->prev = P;
    LST = P;
}

// determine size of _list_
int CEffect_Rain::p_size(Particle* P)
{
    if (0 == P)
        return 0;
    int cnt = 0;
    while (P)
    {
        P = P->next;
        cnt += 1;
    }
    return cnt;
}

// alloc node
CEffect_Rain::Particle* CEffect_Rain::p_allocate()
{
    Particle* P = particle_idle;
    if (0 == P)
        return NULL;
    p_remove(P, particle_idle);
    p_insert(P, particle_active);
    return P;
}

// xr_free node
void CEffect_Rain::p_free(Particle* P)
{
    p_remove(P, particle_active);
    p_insert(P, particle_idle);
}
