#pragma once

// L2 `audio` private: AudioBackend::OpenAL — owns the OpenAL Soft mixer (CSoundRender_CoreA),
// the device token list and the sound environment library.

#include "audio/IAudio.hpp"

class CSoundRender_CoreA;
class SoundEnvironment_LIB;

namespace xray::audio
{
class OpenALAudio final : public IAudio
{
public:
    OpenALAudio() = default;
    ~OpenALAudio() override;

    OpenALAudio(const OpenALAudio&) = delete;
    OpenALAudio& operator=(const OpenALAudio&) = delete;

    [[nodiscard]] AudioBackend GetBackend() const noexcept override { return AudioBackend::OpenAL; }

    void EnumerateDevices() override;
    void Initialize() override;
    void Shutdown() override;

    [[nodiscard]] ISoundManager* GetSoundManager() noexcept override;
    [[nodiscard]] bool IsSoundEnabled() const noexcept override;
    [[nodiscard]] AudioCapabilities GetCapabilities() const override;
    [[nodiscard]] const xr_vector<xr_token>& GetDevicesList() const noexcept override { return m_devices; }

    void DumpStatistics(IAudioStatsSink& sink) override;
    void RefreshEnvLibrary() override;

    // Backend internals (CSoundRender_Core / ALDeviceList).
    [[nodiscard]] xr_vector<xr_token>& DevicesList() noexcept { return m_devices; }
    [[nodiscard]] SoundEnvironment_LIB* get_env_library() const noexcept { return m_environment; }

private:
    void env_load();
    void env_unload();

    CSoundRender_CoreA* m_core{};
    xr_vector<xr_token> m_devices;
    SoundEnvironment_LIB* m_environment{};
};
} // namespace xray::audio
