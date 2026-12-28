#pragma once

#include "xrCore/xrCore.h"
#include "xrCommon/xr_string.h"

#include <algorithm>
#include <chrono>
#include <cstdio>

class IGame_Persistent;

namespace xray::engine
{
enum class LoadPhaseKind : u8
{
    Cdb = 0,
    Spawn,
    Lua,
    ObjectPrefetch,
    ModelsPrefetch,
};

struct LoadStatsSnapshot
{
    double vfs_ms{0.0};
    double xsgc_read_ms{0.0};
    double xsgc_compile_ms{0.0};
    double cdb_ms{0.0};
    double spawn_ms{0.0};
    double lua_ms{0.0};
    double obj_prefetch_ms{0.0};
    double models_prefetch_ms{0.0};
    double upload_cpu_ms{0.0};
    double upload_gpu_ms{0.0};
    double load_draw_ms{0.0};
    double total_ms{0.0};
    u32 xsgc_hits{0};
    u32 xsgc_misses{0};
    u32 textures_uploaded{0};
    u32 load_draw_calls{0};
    u32 load_draw_skipped{0};
};

[[nodiscard]] inline xr_string FormatLoadStatsLine(const LoadStatsSnapshot& s)
{
    char buf[1024]{};
    std::snprintf(buf, sizeof(buf),
                  "* [LOAD_STATS] vfs=%.1fms xsgc_read=%.1fms xsgc_compile=%.1fms(hits=%u,misses=%u) "
                  "cdb=%.1fms spawn=%.1fms lua=%.1fms obj_prefetch=%.1fms models_prefetch=%.1fms "
                  "upload_cpu=%.1fms upload_gpu=%.1fms(textures=%u) load_draw=%.1fms(draws=%u,skipped=%u) "
                  "total=%.1fms",
                  s.vfs_ms, s.xsgc_read_ms, s.xsgc_compile_ms, static_cast<unsigned>(s.xsgc_hits),
                  static_cast<unsigned>(s.xsgc_misses), s.cdb_ms, s.spawn_ms, s.lua_ms, s.obj_prefetch_ms,
                  s.models_prefetch_ms, s.upload_cpu_ms, s.upload_gpu_ms, static_cast<unsigned>(s.textures_uploaded),
                  s.load_draw_ms, static_cast<unsigned>(s.load_draw_calls), static_cast<unsigned>(s.load_draw_skipped),
                  s.total_ms);
    return xr_string(buf);
}

class LoadDrawThrottle
{
public:
    static constexpr std::chrono::milliseconds kMinInterval{33}; // ~30 Hz

    void Reset() noexcept
    {
        m_has_drawn_initial = false;
        m_has_drawn_final = false;
        m_last_draw_time = {};
    }

    [[nodiscard]] bool ShouldDraw(std::chrono::steady_clock::time_point now, int progress_pct,
                                  bool force = false) noexcept
    {
        const int clamped_pct = std::clamp(progress_pct, 0, 100);
        if (!m_has_drawn_initial)
        {
            m_has_drawn_initial = true;
            m_last_draw_time = now;
            if (clamped_pct >= 100)
                m_has_drawn_final = true;
            return true;
        }
        if (clamped_pct >= 100 && !m_has_drawn_final)
        {
            m_has_drawn_final = true;
            m_last_draw_time = now;
            return true;
        }
        if (force)
        {
            m_last_draw_time = now;
            return true;
        }
        if ((now - m_last_draw_time) >= kMinInterval)
        {
            m_last_draw_time = now;
            return true;
        }
        return false;
    }

    [[nodiscard]] bool HasDrawnInitial() const noexcept { return m_has_drawn_initial; }
    [[nodiscard]] bool HasDrawnFinal() const noexcept { return m_has_drawn_final; }
    void MarkFinalDrawn() noexcept { m_has_drawn_final = true; }

private:
    bool m_has_drawn_initial{false};
    bool m_has_drawn_final{false};
    std::chrono::steady_clock::time_point m_last_draw_time{};
};

class ScopedLoadPhaseTimer
{
public:
    ScopedLoadPhaseTimer(IGame_Persistent* persistent, LoadPhaseKind kind) noexcept;
    ~ScopedLoadPhaseTimer() noexcept;

    ScopedLoadPhaseTimer(const ScopedLoadPhaseTimer&) = delete;
    ScopedLoadPhaseTimer& operator=(const ScopedLoadPhaseTimer&) = delete;
    ScopedLoadPhaseTimer(ScopedLoadPhaseTimer&&) = delete;
    ScopedLoadPhaseTimer& operator=(ScopedLoadPhaseTimer&&) = delete;

private:
    IGame_Persistent* m_persistent{nullptr};
    LoadPhaseKind m_kind;
    std::chrono::steady_clock::time_point m_start_tp{};
    double m_start_load_draw_ms{0.0};
    double m_start_lua_ms{0.0};
};
} // namespace xray::engine
