#include "stdafx.h"

#include "OpenALAudio.hpp"

#include "AudioInternal.hpp"
#include "SoundRender_CoreA.h"

namespace xray::audio
{
OpenALAudio::~OpenALAudio()
{
    Shutdown();
}

void OpenALAudio::EnumerateDevices()
{
    ZoneScoped;

    if (m_core)
        return;

    m_core = xr_new<CSoundRender_CoreA>(*this);
    SoundRender = m_core;
    m_core->_initialize_devices_list();

    if (m_devices.empty())
        m_devices.emplace_back(nullptr, -1); // `snd_device` token terminator

    SetDefaultSoundManager(m_core);
}

void OpenALAudio::Initialize()
{
    ZoneScoped;

    if (!m_core || !m_core->bPresent)
        return;

    env_load();
    m_core->_initialize();
}

void OpenALAudio::Shutdown()
{
    ZoneScoped;

    if (!m_core)
        return;

    // Unregister first: a ref_sound destroyed from here on must not reach the dying core.
    SetDefaultSoundManager(nullptr);

    m_core->_clear();
    xr_delete(m_core);
    SoundRender = nullptr;

    env_unload();

    for (auto& token : m_devices)
    {
        pstr tokenName = const_cast<pstr>(token.name);
        xr_free(tokenName);
    }
    m_devices.clear();
}

ISoundManager* OpenALAudio::GetSoundManager() noexcept
{
    return m_core;
}

bool OpenALAudio::IsSoundEnabled() const noexcept
{
    return m_core && m_core->bPresent;
}

AudioCapabilities OpenALAudio::GetCapabilities() const
{
    AudioCapabilities caps;
    if (!m_core)
        return caps;
    caps.present = m_core->bPresent && m_core->bReady;
    caps.efx_active = caps.present && m_core->efx_active();
    caps.hrtf_active = caps.present && m_core->hrtf_active();
    caps.hrtf_status = m_core->hrtf_status();
    caps.device_name = m_core->device_name();
    return caps;
}

void OpenALAudio::DumpStatistics(IAudioStatsSink& sink)
{
    if (!m_core)
        return;
    AudioStats stats;
    m_core->collect_statistics(stats);
    sink.OnAudioStats(stats);
}

void OpenALAudio::RefreshEnvLibrary()
{
    env_unload();
    env_load();
    if (m_core)
        m_core->env_apply();
}

void OpenALAudio::env_load()
{
    string_path fn;
    if (FS.exist(fn, "$game_data$", SNDENV_FILENAME))
    {
        m_environment = xr_new<SoundEnvironment_LIB>();
        m_environment->Load(fn);
    }
}

void OpenALAudio::env_unload()
{
    if (m_environment)
        m_environment->Unload();
    xr_delete(m_environment);
}
} // namespace xray::audio
