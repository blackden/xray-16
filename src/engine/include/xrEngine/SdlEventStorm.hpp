#pragma once

// L3 `engine`: synthetic 500 Hz SDL3 event-storm generator & input process budget telemetry
// for `engine_smoke_test` and `soak_stability` QA stress runs (Wave C / M6 C1).

#include "xrCore/xr_types.h"

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace xray::engine
{
struct SdlEventStormConfig
{
    u32 rate_hz{500};
    u32 window_id{0};
    bool enable_virtual_hotplug{true};
    bool enable_window_focus_events{true};
};

struct SdlEventStormStats
{
    bool running{false};
    bool quiesced{false};
    u32 rate_hz{0};
    u32 user_event_type{0};
    u64 ticks_produced{0};
    u64 events_pushed{0};
    u64 push_failures{0};
    u64 virtual_hotplug_cycles{0};
};

struct InputProcessStats
{
    u64 frames{0};
    double last_ms{0.0};
    double avg_ms{0.0};
    double max_ms{0.0};
};

class SdlEventStorm final
{
public:
    SdlEventStorm() = default;
    ~SdlEventStorm();

    SdlEventStorm(const SdlEventStorm&) = delete;
    SdlEventStorm& operator=(const SdlEventStorm&) = delete;
    SdlEventStorm(SdlEventStorm&&) = delete;
    SdlEventStorm& operator=(SdlEventStorm&&) = delete;

    // Starts the producer thread at `config.rate_hz` (default 500 Hz / 2 ms cadence).
    // Idempotent when already running: updates `window_id` and preserves accumulated stats.
    bool Start(const SdlEventStormConfig& config = {});

    // Stops the producer thread and detaches any virtual joystick created by this storm.
    // Safe to invoke repeatedly and before SDL_Quit().
    void Stop();

    // Pauses the producer thread and waits until no tick is in-flight; detaches any active
    // virtual joystick so one main-thread drain pass leaves zero storm events queued.
    void Quiesce();

    // Resumes the producer thread after Quiesce().
    void Resume();

    void SetWindowId(u32 window_id) noexcept { m_window_id.store(window_id, std::memory_order_release); }

    [[nodiscard]] bool IsRunning() const noexcept { return m_running.load(std::memory_order_acquire); }
    [[nodiscard]] bool IsQuiesced() const noexcept { return m_quiesced.load(std::memory_order_acquire); }
    [[nodiscard]] SdlEventStormStats GetStats() const noexcept;

    // Process-wide shared instance for `-qa_event_storm` and Lua `level.qa_event_storm_*`.
    // Stopped explicitly before SDL_Quit() in CApplication::Run() / ~CApplication().
    static SdlEventStorm& Shared() noexcept;

private:
    void ProducerLoop();
    void DetachVirtualJoystickLocked() noexcept;

    mutable std::mutex m_mutex;
    std::condition_variable m_cv;
    std::thread m_thread;

    std::atomic<bool> m_running{false};
    std::atomic<bool> m_quiesced{false};
    std::atomic<u32> m_window_id{0};

    bool m_stop_requested{false};
    bool m_quiesce_requested{false};
    bool m_in_tick{false};

    u32 m_rate_hz{500};
    u32 m_user_event_type{0};
    u32 m_virtual_joystick_id{0};
    bool m_enable_virtual_hotplug{true};
    bool m_enable_window_focus_events{true};

    std::atomic<u64> m_ticks_produced{0};
    std::atomic<u64> m_events_pushed{0};
    std::atomic<u64> m_push_failures{0};
    std::atomic<u64> m_virtual_hotplug_cycles{0};
};

void RecordInputProcessDurationNs(u64 duration_ns) noexcept;
[[nodiscard]] InputProcessStats GetInputProcessStats() noexcept;
void ResetInputProcessStats() noexcept;
} // namespace xray::engine
