#include "stdafx.h"

#include "NullAudio.hpp"

#include "AudioInternal.hpp"

namespace xray::audio
{
NullAudio::~NullAudio()
{
    Shutdown();
}

void NullAudio::EnumerateDevices()
{
    if (m_registered)
        return;
    if (m_devices.empty())
        m_devices.emplace_back(nullptr, -1); // no devices: `snd_device` token terminator only
    m_registered = true;
    SetDefaultSoundManager(this);
}

void NullAudio::Initialize() {}

void NullAudio::Shutdown()
{
    if (!m_registered)
        return;
    // Unregister first: ref_sound released from here on skips destroy() (see Sound.h).
    SetDefaultSoundManager(nullptr);
    m_registered = false;

    std::scoped_lock lock(m_sources_lock);
    m_sources.clear();
}

ISoundManager* NullAudio::GetSoundManager() noexcept
{
    return m_registered ? this : nullptr;
}

AudioCapabilities NullAudio::GetCapabilities() const
{
    AudioCapabilities caps;
    caps.device_name = "null";
    return caps;
}

void NullAudio::DumpStatistics(IAudioStatsSink& sink)
{
    sink.OnAudioStats(AudioStats{});
}

ISoundScene* NullAudio::create_scene()
{
    ++m_scenes_alive;
    return this;
}

void NullAudio::destroy_scene(ISoundScene*& scene)
{
    if (scene == static_cast<ISoundScene*>(this))
        --m_scenes_alive;
    scene = nullptr;
}

void NullAudio::update(const Fvector& P, const Fvector& /*D*/, const Fvector& /*N*/, const Fvector& /*R*/)
{
    m_listener = P;
}

void NullAudio::statistic(CSound_stats* s0, CSound_stats_ext* /*s1*/)
{
    if (s0)
        *s0 = CSound_stats{0, 0, 0};
}

void NullAudio::play(ref_sound& /*S*/, IGameObject* /*O*/, u32 /*flags*/, float /*delay*/) {}

void NullAudio::play_at_pos(ref_sound& /*S*/, IGameObject* /*O*/, const Fvector& /*pos*/, u32 /*flags*/,
                            float /*delay*/)
{
}

void NullAudio::play_no_feedback(ref_sound& /*S*/, IGameObject* /*O*/, u32 /*flags*/, float /*delay*/, Fvector* /*pos*/,
                                 float* /*vol*/, float* /*freq*/, Fvector2* /*range*/)
{
}

void NullAudio::set_environment(u32 /*id*/, CSound_environment** dst_env)
{
    if (dst_env)
        *dst_env = &m_environment;
}

void NullAudio::set_environment_size(CSound_environment* /*src_env*/, CSound_environment** dst_env)
{
    if (dst_env)
        *dst_env = &m_environment;
}

size_t NullAudio::sources_cached() const
{
    std::scoped_lock lock(m_sources_lock);
    return m_sources.size();
}

NullSoundSource* NullAudio::acquire_source(pcstr name)
{
    // Same key normalisation as the OpenAL source cache: lower case, no extension.
    string_path id;
    xr_strcpy(id, name);
    xr_strlwr(id);
    if (pstr ext = strext(id))
        *ext = 0;

    std::scoped_lock lock(m_sources_lock);
    auto& source = m_sources[id];
    if (!source)
        source = std::make_unique<NullSoundSource>(id);
    return source.get();
}

CSound* NullAudio::create(pcstr fName, esound_type sound_type, u32 game_type)
{
    if (!m_registered || !fName)
        return nullptr;

    auto* snd = xr_new<CSound>(acquire_source(fName));
    snd->g_type = static_cast<int>(game_type == sg_SourceType ? snd->handle->game_type() : game_type);
    snd->s_type = sound_type;
    snd->dwBytesTotal = snd->handle->bytes_total();
    snd->fTimeTotal = snd->handle->length_sec();
    return snd;
}

void NullAudio::destroy(CSound& S)
{
    // Sources are shared through the cache (ref_sound::clone copies the handle); never freed here.
    S.feedback = nullptr;
    S.handle = nullptr;
}

void NullAudio::attach_tail(CSound& S, pcstr fName)
{
    if (!fName || (!S.fn_attached[0].empty() && !S.fn_attached[1].empty()))
        return;
    const u32 idx = S.fn_attached[0].empty() ? 0 : 1;
    S.fn_attached[idx] = acquire_source(fName)->file_name();
}
} // namespace xray::audio
