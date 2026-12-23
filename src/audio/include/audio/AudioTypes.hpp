#pragma once

// L2 `audio` (M3.2 #34): plain value types of the audio service. No OpenAL, no xrEngine.

#include <cstdint>
#include <string>

namespace xray::audio
{
enum class AudioBackend : std::uint8_t
{
    OpenAL, // OpenAL Soft: EFX reverb + HRTF when the device supports them
    Null,   // headless no-op: zero OpenAL calls, zero device opens
};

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
