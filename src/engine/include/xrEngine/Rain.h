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
#include <atomic>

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
    // Updated from worker threads during parallel rain stepping in dxRainRender::Render.
    std::atomic<u32> m_dbg_born_attempts{};
    std::atomic<u32> m_dbg_born_rejected{};
    std::atomic<u32> m_total_born_attempts{};
    std::atomic<u32> m_total_born_rejected{};

    // Monotonic epoch bumped in OnFrame() whenever level static collision geometry changes,
    // invalidating per-thread cover ray caches in Born().
    std::atomic<u64> m_cover_cache_epoch{1};
    const void* m_last_cover_level{};
    const CDB::MODEL* m_last_cover_model{};
    const Fvector* m_last_cover_verts{};
    const CDB::TRI* m_last_cover_tris{};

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
    [[nodiscard]] u32 GetBornAttempts() const { return m_dbg_born_attempts.load(std::memory_order_relaxed); }
    [[nodiscard]] u32 GetBornRejected() const { return m_dbg_born_rejected.load(std::memory_order_relaxed); }

    [[nodiscard]] const DebugStats& GetDebugStats() const
    {
        m_debug.born_attempts = m_total_born_attempts.load(std::memory_order_relaxed);
        m_debug.born_rejected = m_total_born_rejected.load(std::memory_order_relaxed);
        return m_debug;
    }
    void ResetDebugCounters()
    {
        m_total_born_attempts.store(0, std::memory_order_relaxed);
        m_total_born_rejected.store(0, std::memory_order_relaxed);
        m_debug.born_attempts = 0;
        m_debug.born_rejected = 0;
    }

private:
    std::array<collide::ray_cache, SkyProbeCount> m_sky_probe_caches{};
    mutable DebugStats m_debug;
};

#endif // RainH
