#ifndef RainRender_included
#define RainRender_included
#pragma once

#include "xrCore/_sphere.h"
#include "cdb/xr_collide_defs.h" // collide::rq_target

namespace xray::render
{
// Rain simulation state the renderer advances while drawing (M3.4 #36: L3 `CEffect_Rain` derives
// from it and implements the hooks, which need the level collision and sound).
class XR_NOVTABLE RainState
{
public:
    struct Item
    {
        Fvector P;
        Fvector Phit;
        Fvector D;
        float fSpeed;
        u32 dwTime_Life;
        u32 dwTime_Hit;
        u32 uv_set;
        void invalidate()
        {
            dwTime_Life = 0;
            dwTime_Hit = type_max<u32>;
        }
        [[nodiscard]] bool invalidated() const { return dwTime_Life == 0 && dwTime_Hit == type_max<u32>; }
        // Born() parked it under cover until dwTime_Life: not advanced, drawn or splashed.
        void park(u32 until)
        {
            dwTime_Life = until;
            dwTime_Hit = type_max<u32>;
        }
        [[nodiscard]] bool parked() const { return dwTime_Hit == type_max<u32>; }
    };
    struct Particle
    {
        Particle *next, *prev;
        Fmatrix mXForm;
        Fsphere bounds;
        float time;
    };

    xr_vector<Item> items;
    xr_vector<Particle> particle_pool;
    Particle* particle_active{};
    Particle* particle_idle{};

    virtual ~RainState() = default;

    // false: the spawn point is under static cover and the item was parked (no streak, no splash).
    virtual bool Born(Item& dest, float radius) = 0;
    virtual void Hit(Fvector& pos) = 0;
    virtual bool RayPick(const Fvector& s, const Fvector& d, float& range, collide::rq_target tgt) = 0;
    virtual void RenewItem(Item& dest, float height, bool bHit) = 0;
    virtual void p_free(Particle* P) = 0;
};
} // namespace xray::render

class IRainRender
{
public:
    virtual ~IRainRender() { ; }
    virtual void Copy(IRainRender& _in) = 0;

    virtual void Render(xray::render::RainState& owner) = 0;

    virtual const Fsphere& GetDropBounds() const = 0;
};

#endif //	RainRender_included
