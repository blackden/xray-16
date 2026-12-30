#include "stdafx.h"

#include "xrEngine/SdlEventStorm.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <chrono>
#include <cmath>

namespace xray::engine
{
namespace
{
constexpr SDL_JoystickID kSyntheticGamepadId = 0x7FFF0001u;

std::mutex g_input_stats_mutex;
double g_input_total_ms = 0.0;
InputProcessStats g_input_stats{};

bool PushStormEvent(SDL_Event& ev, std::atomic<u64>& pushed, std::atomic<u64>& failures) noexcept
{
    if (SDL_PushEvent(&ev))
    {
        pushed.fetch_add(1, std::memory_order_relaxed);
        return true;
    }
    failures.fetch_add(1, std::memory_order_relaxed);
    return false;
}

// SDL3's SDL_GamepadEventWatcher asserts SDL_JoysticksLocked() on JOYSTICK_* events when dispatched
// through SDL_PushEvent() from outside SDL_LockJoysticks(). SDL_PeepEvents(..., SDL_ADDEVENT) is
// thread-safe and enqueues JOYSTICK_AXIS_MOTION directly without tripping that internal watcher assert.
bool PushRawJoystickEvent(SDL_Event& ev, std::atomic<u64>& pushed, std::atomic<u64>& failures) noexcept
{
    if (SDL_PeepEvents(&ev, 1, SDL_ADDEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST) == 1)
    {
        pushed.fetch_add(1, std::memory_order_relaxed);
        return true;
    }
    failures.fetch_add(1, std::memory_order_relaxed);
    return false;
}
} // namespace

void RecordInputProcessDurationNs(u64 duration_ns) noexcept
{
    const double ms = static_cast<double>(duration_ns) / 1'000'000.0;
    std::lock_guard<std::mutex> lock(g_input_stats_mutex);
    ++g_input_stats.frames;
    g_input_stats.last_ms = ms;
    g_input_total_ms += ms;
    g_input_stats.avg_ms = g_input_total_ms / static_cast<double>(g_input_stats.frames);
    if (ms > g_input_stats.max_ms)
        g_input_stats.max_ms = ms;
}

InputProcessStats GetInputProcessStats() noexcept
{
    std::lock_guard<std::mutex> lock(g_input_stats_mutex);
    return g_input_stats;
}

void ResetInputProcessStats() noexcept
{
    std::lock_guard<std::mutex> lock(g_input_stats_mutex);
    g_input_total_ms = 0.0;
    g_input_stats = {};
}

SdlEventStorm::~SdlEventStorm()
{
    Stop();
}

SdlEventStorm& SdlEventStorm::Shared() noexcept
{
    static SdlEventStorm instance;
    return instance;
}

bool SdlEventStorm::Start(const SdlEventStormConfig& config)
{
    if (!SDL_WasInit(SDL_INIT_EVENTS))
        return false;

    std::lock_guard<std::mutex> lock(m_mutex);
    m_window_id.store(config.window_id, std::memory_order_release);

    if (m_running.load(std::memory_order_acquire))
        return true;

    m_rate_hz = std::clamp<u32>(config.rate_hz ? config.rate_hz : 500u, 1u, 2000u);
    m_enable_virtual_hotplug = config.enable_virtual_hotplug;
    m_enable_window_focus_events = config.enable_window_focus_events;

    const Uint32 registered = SDL_RegisterEvents(1);
    m_user_event_type = (registered != static_cast<Uint32>(-1)) ? registered : 0u;

    m_ticks_produced.store(0, std::memory_order_relaxed);
    m_events_pushed.store(0, std::memory_order_relaxed);
    m_push_failures.store(0, std::memory_order_relaxed);
    m_virtual_hotplug_cycles.store(0, std::memory_order_relaxed);

    m_stop_requested = false;
    m_quiesce_requested = false;
    m_in_tick = false;
    m_quiesced.store(false, std::memory_order_release);
    m_running.store(true, std::memory_order_release);

    m_thread = std::thread(&SdlEventStorm::ProducerLoop, this);
    return true;
}

void SdlEventStorm::Stop()
{
    std::thread thread_to_join;
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        if (!m_running.load(std::memory_order_acquire) && !m_thread.joinable())
        {
            DetachVirtualJoystickLocked();
            m_user_event_type = 0;
            return;
        }
        m_stop_requested = true;
        m_quiesce_requested = false;
        m_cv.notify_all();
        m_cv.wait(lock, [this] { return !m_in_tick; });
        thread_to_join = std::move(m_thread);
    }

    if (thread_to_join.joinable())
        thread_to_join.join();

    std::lock_guard<std::mutex> lock(m_mutex);
    DetachVirtualJoystickLocked();
    m_user_event_type = 0;
    m_quiesced.store(false, std::memory_order_release);
    m_running.store(false, std::memory_order_release);
}

void SdlEventStorm::Quiesce()
{
    std::unique_lock<std::mutex> lock(m_mutex);
    if (!m_running.load(std::memory_order_acquire))
        return;

    m_quiesce_requested = true;
    m_cv.notify_all();
    m_cv.wait(lock, [this] { return !m_in_tick; });
    DetachVirtualJoystickLocked();

    const u32 win_id = m_window_id.load(std::memory_order_acquire);
    if (m_enable_window_focus_events && win_id != 0 && SDL_WasInit(SDL_INIT_EVENTS))
    {
        SDL_Event focus_ev{};
        focus_ev.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
        focus_ev.window.windowID = static_cast<SDL_WindowID>(win_id);
        PushStormEvent(focus_ev, m_events_pushed, m_push_failures);
    }

    m_quiesced.store(true, std::memory_order_release);
}

void SdlEventStorm::Resume()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_running.load(std::memory_order_acquire))
        return;

    m_quiesce_requested = false;
    m_quiesced.store(false, std::memory_order_release);
    m_cv.notify_all();
}

SdlEventStormStats SdlEventStorm::GetStats() const noexcept
{
    std::lock_guard<std::mutex> lock(m_mutex);
    SdlEventStormStats stats;
    stats.running = m_running.load(std::memory_order_acquire);
    stats.quiesced = m_quiesced.load(std::memory_order_acquire);
    stats.rate_hz = stats.running ? m_rate_hz : 0u;
    stats.user_event_type = m_user_event_type;
    stats.ticks_produced = m_ticks_produced.load(std::memory_order_acquire);
    stats.events_pushed = m_events_pushed.load(std::memory_order_acquire);
    stats.push_failures = m_push_failures.load(std::memory_order_acquire);
    stats.virtual_hotplug_cycles = m_virtual_hotplug_cycles.load(std::memory_order_acquire);
    return stats;
}

void SdlEventStorm::DetachVirtualJoystickLocked() noexcept
{
    if (m_virtual_joystick_id != 0)
    {
        if (SDL_WasInit(SDL_INIT_GAMEPAD) || SDL_WasInit(SDL_INIT_JOYSTICK))
            SDL_DetachVirtualJoystick(static_cast<SDL_JoystickID>(m_virtual_joystick_id));
        m_virtual_joystick_id = 0;
    }
}

void SdlEventStorm::ProducerLoop()
{
    std::unique_lock<std::mutex> lock(m_mutex);
    const auto period = std::chrono::nanoseconds(1'000'000'000ULL / static_cast<u64>(m_rate_hz));
    auto next_tick = std::chrono::steady_clock::now();

    while (!m_stop_requested)
    {
        if (m_quiesce_requested)
        {
            m_quiesced.store(true, std::memory_order_release);
            m_cv.notify_all();
            m_cv.wait(lock, [this] { return m_stop_requested || !m_quiesce_requested; });
            m_quiesced.store(false, std::memory_order_release);
            next_tick = std::chrono::steady_clock::now();
            continue;
        }

        m_in_tick = true;
        const bool virtual_hotplug = m_enable_virtual_hotplug;
        const bool window_focus = m_enable_window_focus_events;
        const u32 user_type = m_user_event_type;
        const u32 win_id = m_window_id.load(std::memory_order_acquire);
        const u64 tick = m_ticks_produced.load(std::memory_order_relaxed);
        SDL_JoystickID vjoy_id = static_cast<SDL_JoystickID>(m_virtual_joystick_id);
        lock.unlock();

        // 1. Periodic virtual gamepad hotplug (every 25 ticks = 50 ms at 500 Hz) + synthetic IDs.
        if ((tick % 25u) == 0u)
        {
            if (virtual_hotplug && SDL_WasInit(SDL_INIT_GAMEPAD) != 0)
            {
                if (vjoy_id == 0)
                {
                    SDL_VirtualJoystickDesc vdesc{};
                    SDL_INIT_INTERFACE(&vdesc);
                    vdesc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
                    vdesc.naxes = SDL_GAMEPAD_AXIS_COUNT;
                    vdesc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
                    vdesc.button_mask = (1u << SDL_GAMEPAD_BUTTON_SOUTH) | (1u << SDL_GAMEPAD_BUTTON_EAST);
                    vdesc.axis_mask = (1u << SDL_GAMEPAD_AXIS_LEFTX) | (1u << SDL_GAMEPAD_AXIS_LEFTY) |
                                      (1u << SDL_GAMEPAD_AXIS_RIGHTX) | (1u << SDL_GAMEPAD_AXIS_RIGHTY) |
                                      (1u << SDL_GAMEPAD_AXIS_LEFT_TRIGGER) | (1u << SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
                    vdesc.name = "OpenXRay Storm Virtual Gamepad";
                    const SDL_JoystickID attached = SDL_AttachVirtualJoystick(&vdesc);
                    if (attached != 0)
                    {
                        vjoy_id = attached;
                        m_virtual_hotplug_cycles.fetch_add(1, std::memory_order_relaxed);
                    }
                }
                else
                {
                    SDL_DetachVirtualJoystick(vjoy_id);
                    vjoy_id = 0;
                    m_virtual_hotplug_cycles.fetch_add(1, std::memory_order_relaxed);
                }
            }

            SDL_Event synth_hotplug{};
            synth_hotplug.type = ((tick / 25u) % 2u == 0u) ? SDL_EVENT_GAMEPAD_ADDED : SDL_EVENT_GAMEPAD_REMOVED;
            synth_hotplug.gdevice.which = kSyntheticGamepadId;
            PushStormEvent(synth_hotplug, m_events_pushed, m_push_failures);
        }

        const SDL_JoystickID target_id = vjoy_id != 0 ? vjoy_id : kSyntheticGamepadId;
        const float phase = static_cast<float>(tick % 100u) * 0.062831853f; // 0..2pi over 100 ticks
        const float wave = std::sin(phase);

        // 2. Gamepad axis motion (sticks + triggers).
        {
            const Uint8 axis = static_cast<Uint8>(tick % static_cast<u64>(SDL_GAMEPAD_AXIS_COUNT));
            const bool is_trigger = axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER || axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER;
            const Sint16 val = is_trigger
                                   ? static_cast<Sint16>(std::clamp((wave * 0.5f + 0.5f) * 28000.0f, 0.0f, 32767.0f))
                                   : static_cast<Sint16>(std::clamp(wave * 24000.0f, -32767.0f, 32767.0f));

            SDL_Event ev{};
            ev.type = SDL_EVENT_GAMEPAD_AXIS_MOTION;
            ev.gaxis.which = target_id;
            ev.gaxis.axis = axis;
            ev.gaxis.value = val;
            PushStormEvent(ev, m_events_pushed, m_push_failures);
        }

        // 3. Gamepad gyroscope sensor update.
        {
            SDL_Event ev{};
            ev.type = SDL_EVENT_GAMEPAD_SENSOR_UPDATE;
            ev.gsensor.which = target_id;
            ev.gsensor.sensor = SDL_SENSOR_GYRO;
            ev.gsensor.data[0] = wave * 0.02f;
            ev.gsensor.data[1] = -wave * 0.02f;
            ev.gsensor.data[2] = 0.005f;
            ev.gsensor.sensor_timestamp = SDL_GetTicksNS();
            PushStormEvent(ev, m_events_pushed, m_push_failures);
        }

        // 4. Gamepad touchpad down/motion/up cycle.
        {
            constexpr SDL_EventType touch_types[3] = {
                SDL_EVENT_GAMEPAD_TOUCHPAD_DOWN,
                SDL_EVENT_GAMEPAD_TOUCHPAD_MOTION,
                SDL_EVENT_GAMEPAD_TOUCHPAD_UP,
            };
            const u64 touch_phase = tick % 3u;
            SDL_Event ev{};
            ev.type = touch_types[touch_phase];
            ev.gtouchpad.which = target_id;
            ev.gtouchpad.touchpad = 0;
            ev.gtouchpad.finger = 0;
            ev.gtouchpad.x = 0.5f + 0.25f * wave;
            ev.gtouchpad.y = 0.5f;
            ev.gtouchpad.pressure = (touch_phase == 2u) ? 0.0f : 0.75f;
            PushStormEvent(ev, m_events_pushed, m_push_failures);
        }

        // 5. Raw joystick axis motion.
        {
            SDL_Event ev{};
            ev.type = SDL_EVENT_JOYSTICK_AXIS_MOTION;
            ev.jaxis.which = target_id;
            ev.jaxis.axis = 0;
            ev.jaxis.value = static_cast<Sint16>(std::clamp(wave * 16000.0f, -32767.0f, 32767.0f));
            PushRawJoystickEvent(ev, m_events_pushed, m_push_failures);
        }

        // 6. Registered SDL_EVENT_USER event.
        if (user_type >= SDL_EVENT_USER)
        {
            SDL_Event ev{};
            ev.type = user_type;
            ev.user.windowID = static_cast<SDL_WindowID>(win_id);
            ev.user.code = static_cast<Sint32>(tick & 0x7FFFFFFFull);
            PushStormEvent(ev, m_events_pushed, m_push_failures);
        }

        // 7. Window focus churn (every 4th tick, alternating lost/gained).
        if (window_focus && (tick % 4u) == 0u)
        {
            SDL_Event ev{};
            ev.type = ((tick / 4u) % 2u == 0u) ? SDL_EVENT_WINDOW_FOCUS_LOST : SDL_EVENT_WINDOW_FOCUS_GAINED;
            ev.window.windowID = static_cast<SDL_WindowID>(win_id);
            PushStormEvent(ev, m_events_pushed, m_push_failures);
        }

        m_ticks_produced.fetch_add(1, std::memory_order_release);

        lock.lock();
        m_virtual_joystick_id = static_cast<u32>(vjoy_id);
        m_in_tick = false;
        m_cv.notify_all();

        if (m_stop_requested || m_quiesce_requested)
            continue;

        const auto now = std::chrono::steady_clock::now();
        next_tick += period;
        if (next_tick < now)
            next_tick = now + period;

        m_cv.wait_until(lock, next_tick, [this] { return m_stop_requested || m_quiesce_requested; });
    }
}
} // namespace xray::engine
