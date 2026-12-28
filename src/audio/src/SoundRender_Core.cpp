#include "stdafx.h"

#include "Common/LevelStructure.hpp"
#include "SoundRender_Core.h"
#include "SoundRender_Source.h"
#include "SoundRender_Emitter.h"

Flags32 psSoundFlags = {ss_Hardware | ss_EFX | ss_UseFloat32};

int psSoundTargets = 64;
float psSoundOcclusionScale = 0.5f;
float psSoundTimeFactor = 1.0f;
float psSoundCull = 0.01f;
float psSoundRolloff = 0.75f;
u32 psSoundModel = 0;
float psSoundVEffects = 1.0f;
float psSoundVFactor = 1.0f;

float psSoundVMusic = 1.f;
int psSoundCacheSizeMB = 32;
int psSoundEFXPreset = 0;
u32 psSoundHrtfMode = 0;
const xr_token snd_hrtf_token[] = {
    {"auto", 0},
    {"on", 1},
    {"off", 2},
    {nullptr, -1},
};

CSoundRender_Core* SoundRender = nullptr;

CSoundRender_Core::CSoundRender_Core(xray::audio::OpenALAudio& p) : Parent(p)
{
    bPresent = false;
    s_emitters_u = 0;
    e_current.set_identity();
    e_target.set_identity();
    bReady = false;
    isLocked.store(false, std::memory_order_release);
    fTimer_Value = Timer.GetElapsed_sec();
    fTimer_Delta = 0.0f;
    fTimerPersistent_Value = TimerPersistent.GetElapsed_sec();
    fTimerPersistent_Delta = 0.0f;
}

void CSoundRender_Core::_initialize()
{
    Timer.Start();
    TimerPersistent.Start();

    load_sound_params(true);

    bPresent = true;

    bReady = true;
}

void CSoundRender_Core::load_sound_params(bool forceReload)
{
    ScopeLock scope(&m_sound_params_lock);
    if (m_sound_params_loaded && !forceReload)
        return;

    m_sound_params.Clear();
    m_sound_params_loaded = true;

    string_path fn;
    if (xr_FS && FS.exist(fn, "$game_config$", "audio" DELIMITER "sound_params.ltx"))
    {
        CInifile ini(fn, TRUE, TRUE, FALSE);
        m_sound_params.LoadFromIni(ini);
    }
}

void CSoundRender_Core::_clear()
{
    bReady = false;

    // remove sources
    for (auto& kv : s_sources)
    {
        xr_delete(kv.second);
    }
    s_sources.clear();
}

ISoundScene* CSoundRender_Core::create_scene()
{
    return m_scenes.emplace_back(xr_new<CSoundRender_Scene>());
}

void CSoundRender_Core::destroy_scene(ISoundScene*& sound_scene)
{
    m_scenes.erase(std::remove(m_scenes.begin(), m_scenes.end(), sound_scene), m_scenes.end());
    xr_delete(sound_scene);
}

void CSoundRender_Core::stop_emitters()
{
    for (const auto& scene : m_scenes)
        scene->stop_emitters();
}

int CSoundRender_Core::pause_emitters(bool pauseState)
{
    int cnt = 0;
    for (const auto& scene : m_scenes)
        cnt += scene->pause_emitters(pauseState);
    return cnt;
}

void CSoundRender_Core::_restart()
{
    load_sound_params(true);
    env_apply();
}

CSound* CSoundRender_Core::create(pcstr fName, esound_type sound_type, u32 game_type)
{
    if (!bPresent)
        return nullptr;

    string_path fn;
    xr_strcpy(fn, fName);
    if (strext(fn))
        *strext(fn) = 0;

    CSoundRender_Source* handle = i_create_source(fn);
    if (!handle)
        return nullptr;

    auto* snd = xr_new<CSound>(handle);

    snd->g_type = game_type;
    if (game_type == sg_SourceType)
        snd->g_type = snd->handle->game_type();

    snd->s_type = sound_type;

    snd->dwBytesTotal = snd->handle->bytes_total();
    snd->fTimeTotal = snd->handle->length_sec();

    return snd;
}

void CSoundRender_Core::attach_tail(CSound& snd, pcstr fName)
{
    if (!bPresent)
        return;
    string_path fn;
    xr_strcpy(fn, fName);
    if (strext(fn))
        *strext(fn) = 0;
    if (!snd.fn_attached[0].empty() && !snd.fn_attached[1].empty())
    {
#ifndef MASTER_GOLD
        Msg("! 2 file already in queue [%s][%s]", snd.fn_attached[0].c_str(), snd.fn_attached[1].c_str());
#endif
        return;
    }

    const u32 idx = snd.fn_attached[0].empty() ? 0 : 1;

    snd.fn_attached[idx] = fn;

    CSoundRender_Source* s = i_create_source(fn);
    snd.dwBytesTotal += s->bytes_total();
    snd.fTimeTotal += s->length_sec();
    if (snd.feedback)
        ((CSoundRender_Emitter*)snd.feedback)->fTimeToStop += s->length_sec();

    i_destroy_source(s);
}

void CSoundRender_Core::destroy(CSound& S)
{
    if (auto* emitter = (CSoundRender_Emitter*)S.feedback)
    {
        emitter->stop(false);
        VERIFY(S.feedback == nullptr);
    }
    i_destroy_source((CSoundRender_Source*)S.handle);
    S.handle = nullptr;
}

void CSoundRender_Core::env_apply()
{
    /*
    // Force all sounds to change their environment
    // (set their positions to signal changes in environment)
    for (u32 it = 0; it < s_emitters.size(); it++)
    {
        CSoundRender_Emitter* pEmitter = s_emitters[it];
        const CSound_params* pParams = pEmitter->get_params();
        pEmitter->set_position(pParams->position);
    }
    */
    bListenerMoved = true;
}

void CSoundRender_Core::update_listener(const Fvector& P, const Fvector& D, const Fvector& N, const Fvector& R,
                                        float dt)
{
    if (!Listener.position.similar(P))
    {
        Listener.position = P;
        bListenerMoved = true;
    }
    Listener.orientation[0] = D;
    Listener.orientation[1] = N;
    Listener.orientation[2] = R;

    if (!m_effects)
        return;

    if (!psSoundFlags.test(ss_EFX))
    {
        // `snd_efx 0`: drop the committed reverb from the aux slot, else it keeps playing stale.
        if (m_effects_attached)
        {
            m_effects->detach();
            m_effects_attached = false;
        }
        return;
    }

    // Update effects
    if (bListenerMoved && DefaultSoundScene)
    {
        bListenerMoved = false;
        e_target = *static_cast<CSoundRender_Environment*>(DefaultSoundScene->get_environment(P));
    }

    e_current.lerp(e_current, e_target, fTimer_Delta);

    m_effects->set_listener(e_current);
    m_effects->commit();
    m_effects_attached = true;
}

bool CSoundRender_Core::efx_active() const
{
    return m_effects && m_effects->initialized() && psSoundFlags.test(ss_EFX);
}

void CSoundRender_Core::refresh_sources()
{
    stop_emitters();
    load_sound_params(true);

    xr_vector<CSoundRender_Source*> sources;
    {
        ScopeLock scope(&s_sources_lock);
        sources.reserve(s_sources.size());
        for (const auto& kv : s_sources)
            sources.push_back(kv.second);
    }

    for (CSoundRender_Source* s : sources)
    {
        s->unload();
        s->load(s->file_name());
    }
}
