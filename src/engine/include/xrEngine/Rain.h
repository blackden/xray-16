// Rain.h: interface for the CRain class.
//
//////////////////////////////////////////////////////////////////////

#ifndef RainH
#define RainH
#pragma once

#include "cdb/xr_collide_defs.h"

#include "Include/xrRender/FactoryPtr.h"
#include "Include/xrRender/RainRender.h"

#include <array>

// refs
class IRender_DetailModel;

// Items, particles and the render-driven hooks: xray::render::RainState (L2 contract, M3.4 #36).
class CEffect_Rain final : public xray::render::RainState
{
private:
    enum States
    {
        stIdle = 0,
        stWorking
    };

private:
    // Visualization (rain) and (drops)
    FactoryPtr<IRainRender> m_pRender;

    // Data and logic
    States state;

    // Sounds
    ref_sound snd_Ambient;

    // Sky visibility around the camera, 0 (covered) .. 1 (open sky), smoothed over time.
    // Comes from the upward static ray probe in OnFrame(); modulates the ambient rain volume.
    float m_hemi_factor{};

    // Per-frame spawn statistics of the indoor gate in Born() (weather debug panel, #38).
    u32 m_dbg_born_attempts{};
    u32 m_dbg_born_rejected{};

    // Utilities
    void p_create();
    void p_destroy();

    void p_remove(Particle* P, Particle*& LST);
    void p_insert(Particle* P, Particle*& LST);
    int p_size(Particle* LST);
    Particle* p_allocate();
    void p_free(Particle* P) override;

    // Some methods
    bool Born(Item& dest, float radius) override;
    void Hit(Fvector& pos) override;
    bool RayPick(const Fvector& s, const Fvector& d, float& range, collide::rq_target tgt) override;
    void RenewItem(Item& dest, float height, bool bHit) override;

public:
    static constexpr size_t SkyProbeCount = 5;

    // Dev tools "Weather Gate" (M3.6 #38): what gated the rain at the camera.
    struct DebugStats
    {
        float hemi_visibility{}; // smoothed sky visibility at the camera (m_hemi_factor), 0..1
        bool working{};          // rain state machine is running (drops and ambient sound)
        u32 born_attempts{};     // drop spawns since ResetDebugCounters()
        u32 born_rejected{};     // spawns rejected under static cover since ResetDebugCounters()
    };

    CEffect_Rain();
    ~CEffect_Rain() override;

    void Render();
    void OnFrame();

    // Explicit sequencing helper: RayPick mutates height before RenewItem reads it by value.
    static void PickAndRenew(xray::render::RainState& state, Item& dest, float max_dist);

    [[nodiscard]] float GetSkyVisibility() const { return m_hemi_factor; }
    [[nodiscard]] u32 GetBornAttempts() const { return m_dbg_born_attempts; }
    [[nodiscard]] u32 GetBornRejected() const { return m_dbg_born_rejected; }

    [[nodiscard]] const DebugStats& GetDebugStats() const { return m_debug; }
    void ResetDebugCounters()
    {
        m_debug.born_attempts = 0;
        m_debug.born_rejected = 0;
    }

private:
    std::array<collide::ray_cache, SkyProbeCount> m_sky_probe_caches{};
    DebugStats m_debug;
};

#endif // RainH
