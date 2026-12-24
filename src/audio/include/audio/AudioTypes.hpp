#pragma once

// L2 `audio` (M3.2 #34): plain value types of the audio service. No OpenAL, no xrEngine.

#include <algorithm>
#include <cstdint>
#include <string>

namespace xray::audio
{
enum class AudioBackend : std::uint8_t
{
    OpenAL, // OpenAL Soft: EFX reverb + HRTF when the device supports them
    Null,   // headless no-op: zero OpenAL calls, zero device opens
};

enum class HrtfMode : std::uint8_t
{
    Auto = 0, // ALC_DONT_CARE_SOFT (auto-enables on headphones)
    On = 1,   // ALC_TRUE
    Off = 2,  // ALC_FALSE
};

enum class HrtfRequest : std::uint8_t
{
    DontCare = 0,
    Enable = 1,
    Disable = 2,
};

[[nodiscard]] constexpr HrtfRequest ResolveHrtfRequest(HrtfMode mode) noexcept
{
    switch (mode)
    {
    case HrtfMode::On:
        return HrtfRequest::Enable;
    case HrtfMode::Off:
        return HrtfRequest::Disable;
    case HrtfMode::Auto:
    default:
        return HrtfRequest::DontCare;
    }
}

[[nodiscard]] constexpr HrtfMode NormalizeHrtfMode(std::uint32_t raw) noexcept
{
    switch (raw)
    {
    case 1:
        return HrtfMode::On;
    case 2:
        return HrtfMode::Off;
    case 0:
    default:
        return HrtfMode::Auto;
    }
}

[[nodiscard]] constexpr const char* HrtfModeName(HrtfMode mode) noexcept
{
    switch (mode)
    {
    case HrtfMode::On:
        return "on";
    case HrtfMode::Off:
        return "off";
    case HrtfMode::Auto:
    default:
        return "auto";
    }
}

[[nodiscard]] inline float ComputeEmitterPriority(bool is2D, bool isPlaying, float smoothVolume, float priorityScale,
                                                  float distToListener, float minDistance, float rolloff) noexcept
{
    float att = 1.0f;
    if (!is2D)
    {
        const float denom = rolloff * distToListener;
        att = denom <= 1e-5f ? 1.0f : std::clamp(minDistance / denom, 0.0f, 1.0f);
    }
    const float hysteresis = isPlaying ? 1.15f : 1.0f;
    return smoothVolume * att * priorityScale * hysteresis;
}

// Matches `SOUND_TYPE_WORLD_AMBIENT` (`xrServerEntities/ai_sounds.h`: SOUND_TYPE_WORLD |
// SOUND_TYPE_AMBIENT). Kept here so the emitter can skip occlusion for world ambience without
// including L4.
inline constexpr std::uint32_t AUDIO_GAME_TYPE_WORLD_AMBIENT = 0x08000080u;

// `ALC_HRTF_STATUS_SOFT` value; `hrtf_status_unknown` until a device has been opened.
inline constexpr int hrtf_status_unknown = -1;

// What the running backend actually delivers (#169). Defaults describe "no audio".
struct AudioCapabilities
{
    bool present{};                       // an output device is open and mixing
    bool efx_active{};                    // EFX reverb created and `snd_efx` enabled
    bool hrtf_active{};                   // ALC_HRTF_SOFT reports enabled
    int hrtf_status{hrtf_status_unknown}; // raw ALC_HRTF_STATUS_SOFT, or hrtf_status_unknown
    std::string device_name;              // opened device, empty if none
};

// One frame of mixer statistics, handed to L3 through IAudioStatsSink.
struct AudioStats
{
    float update_ms{}; // ISoundManager::update() time of the last frame
    float render_ms{}; // ISoundManager::render() time of the last frame
    std::uint32_t rendered{};
    std::uint32_t simulated{};
    std::uint32_t events{};
};

[[nodiscard]] constexpr const char* BackendName(AudioBackend backend) noexcept
{
    return backend == AudioBackend::Null ? "null" : "openal";
}
} // namespace xray::audio
