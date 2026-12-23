#pragma once

// L2 `audio` (M3.2 #34): the audio service interface owned by L3 (`CEngine::Sound`).
//
// Lifecycle (one instance per process):
//   CreateAudio(backend) → EnumerateDevices() → Initialize() → … frames … → Shutdown()
// EnumerateDevices() may run on a worker thread; everything else runs on the main thread.
// EnumerateDevices() registers the backend's ISoundManager as the process default
// (`GetDefaultSoundManager()`, used by `ref_sound`); Shutdown() unregisters it first, so a
// `ref_sound` released after Shutdown() is a no-op instead of a use-after-free.

#include <memory>
#include <string>

#include "audio/AudioTypes.hpp"
#include "xrSound/Sound.h"

namespace xray::audio
{
// L3 implements this to print mixer statistics (xrEngine routes it to IGameFont).
class IAudioStatsSink
{
public:
    virtual ~IAudioStatsSink() = default;
    virtual void OnAudioStats(const AudioStats& stats) = 0;
};

class IAudio
{
public:
    virtual ~IAudio() = default;

    [[nodiscard]] virtual AudioBackend GetBackend() const noexcept = 0;

    // Phase 1: list output devices (no device stays open) and register the default manager.
    virtual void EnumerateDevices() = 0;
    // Phase 2: load the sound environment library and open the selected device.
    virtual void Initialize() = 0;
    // Stop everything, unregister the default manager, close the device. Idempotent.
    virtual void Shutdown() = 0;

    // Valid between EnumerateDevices() and Shutdown(), else nullptr.
    [[nodiscard]] virtual ISoundManager* GetSoundManager() noexcept = 0;
    // True while a device is open and mixing (`Engine.Sound.IsSoundEnabled()` for L4).
    [[nodiscard]] virtual bool IsSoundEnabled() const noexcept = 0;
    [[nodiscard]] virtual AudioCapabilities GetCapabilities() const = 0;
    // `snd_device` console tokens, terminated by `{nullptr, -1}` once enumerated.
    [[nodiscard]] virtual const xr_vector<xr_token>& GetDevicesList() const noexcept = 0;

    // Report the last frame's statistics to `sink` and start a new measurement frame.
    virtual void DumpStatistics(IAudioStatsSink& sink) = 0;
    // Reload `sEnvironment.xr` and re-apply the listener environment.
    virtual void RefreshEnvLibrary() = 0;
};

// `-nosound`, `-headless` or `-platform null` select AudioBackend::Null, else OpenAL.
[[nodiscard]] AudioBackend SelectAudioBackend(const char* commandLine) noexcept;

[[nodiscard]] std::unique_ptr<IAudio> CreateAudio(AudioBackend backend);

// User-visible `# AUDIO:` line when audio is degraded (no device, null backend, no EFX or no
// HRTF); empty when EFX + HRTF are both active (#169).
[[nodiscard]] std::string DescribeDegradation(AudioBackend backend, const AudioCapabilities& caps);
} // namespace xray::audio
