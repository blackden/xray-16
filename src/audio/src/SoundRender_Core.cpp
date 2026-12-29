#include "stdafx.h"

#include "Common/LevelStructure.hpp"
#include "SoundRender_Core.h"
#include "SoundRender_Source.h"
#include "SoundRender_Emitter.h"

#include <cstring>
#include <thread>
#include <vector>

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
int psSoundPcmCacheMB = 48;
int psSoundEFXPreset = 0;
u32 psSoundHrtfMode = 0;
const xr_token snd_hrtf_token[] = {
    {"auto", 0},
    {"on", 1},
    {"off", 2},
    {nullptr, -1},
};

CSoundRender_Core* SoundRender = nullptr;

std::shared_ptr<const xr_vector<u8>> SoundPcmCache::Lookup(const xr_string& key, SoundFormat expected_format)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto it = m_index.find(key);
    if (it == m_index.end())
        return {};

    if (it->second->format != expected_format)
    {
        if (it->second->pcm)
            m_total_bytes -= it->second->pcm->size();
        m_lru.erase(it->second);
        m_index.erase(it);
        return {};
    }

    m_lru.splice(m_lru.begin(), m_lru, it->second);
    return it->second->pcm;
}

void SoundPcmCache::Insert(const xr_string& key, SoundFormat format, std::shared_ptr<const xr_vector<u8>> pcm,
                           size_t max_bytes)
{
    if (max_bytes == 0 || !pcm || pcm->empty() || pcm->size() > kMaxEntryBytes || pcm->size() > max_bytes)
        return;

    std::lock_guard<std::mutex> lock(m_mutex);
    if (const auto it = m_index.find(key); it != m_index.end())
    {
        if (it->second->format == format && it->second->pcm)
        {
            m_lru.splice(m_lru.begin(), m_lru, it->second);
            return;
        }
        if (it->second->pcm)
            m_total_bytes -= it->second->pcm->size();
        m_lru.erase(it->second);
        m_index.erase(it);
    }

    const size_t entry_bytes = pcm->size();
    while (m_total_bytes + entry_bytes > max_bytes && !m_lru.empty())
    {
        const auto last = std::prev(m_lru.end());
        if (last->pcm)
            m_total_bytes -= last->pcm->size();
        m_index.erase(last->key);
        m_lru.erase(last);
    }

    m_lru.push_front(Entry{key, format, std::move(pcm)});
    m_index.emplace(key, m_lru.begin());
    m_total_bytes += entry_bytes;
}

void SoundPcmCache::EvictToBudget(size_t max_bytes)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    while (m_total_bytes > max_bytes && !m_lru.empty())
    {
        const auto last = std::prev(m_lru.end());
        if (last->pcm)
            m_total_bytes -= last->pcm->size();
        m_index.erase(last->key);
        m_lru.erase(last);
    }
}

void SoundPcmCache::Clear()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_index.clear();
    m_lru.clear();
    m_total_bytes = 0;
}

size_t SoundPcmCache::TotalBytes() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_total_bytes;
}

size_t SoundPcmCache::EntryCount() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_lru.size();
}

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
    m_pcm_cache.Clear();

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
    m_pcm_cache.Clear();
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

namespace xray::audio
{
bool VerifySoundPcmCacheForTest(pcstr short_name, pcstr long_name, const char* short_os_path)
{
    if (!SoundRender)
        return false;

    // 1. Unit checks on SoundPcmCache LRU, >4 MiB cap, 0-cap disable, and format mismatch eviction.
    {
        SoundPcmCache cache;
        constexpr size_t kMiB = 1024u * 1024u;
        auto a = std::make_shared<xr_vector<u8>>(2u * kMiB, 0x11);
        auto b = std::make_shared<xr_vector<u8>>(1u * kMiB, 0x22);
        auto c = std::make_shared<xr_vector<u8>>(1u * kMiB, 0x33);
        auto too_big = std::make_shared<xr_vector<u8>>(4u * kMiB + 1u, 0x44);

        cache.Insert("too_big", SoundFormat::PCM, too_big, 8u * kMiB);
        if (cache.EntryCount() != 0u)
            return false;

        cache.Insert("disabled", SoundFormat::PCM, b, 0u);
        if (cache.EntryCount() != 0u)
            return false;

        cache.Insert("a", SoundFormat::PCM, a, 3u * kMiB);
        cache.Insert("b", SoundFormat::PCM, b, 3u * kMiB);
        if (cache.EntryCount() != 2u || cache.TotalBytes() != 3u * kMiB)
            return false;

        // Touch "a" so "b" becomes LRU, then insert "c" (1 MiB) -> "b" must evict, "a" & "c" remain.
        if (!cache.Lookup("a", SoundFormat::PCM))
            return false;
        cache.Insert("c", SoundFormat::PCM, c, 3u * kMiB);
        if (cache.EntryCount() != 2u || cache.TotalBytes() != 3u * kMiB)
            return false;
        if (cache.Lookup("b", SoundFormat::PCM) != nullptr)
            return false;
        if (cache.Lookup("a", SoundFormat::PCM) == nullptr || cache.Lookup("c", SoundFormat::PCM) == nullptr)
            return false;

        // Format mismatch must miss and drop the stale entry.
        if (cache.Lookup("a", SoundFormat::Float32) != nullptr)
            return false;
        if (cache.EntryCount() != 1u || cache.TotalBytes() != 1u * kMiB)
            return false;

        cache.Clear();
        if (cache.EntryCount() != 0u || cache.TotalBytes() != 0u)
            return false;
    }

    // 2. Live CSoundRender_Source + CSoundRender_Emitter::fill_data() checks.
    SoundRender->pcm_cache().Clear();
    const int saved_mb = psSoundPcmCacheMB;
    psSoundPcmCacheMB = 48;

    CSoundRender_Source* short_src = SoundRender->i_create_source(short_name);
    CSoundRender_Source* long_src = SoundRender->i_create_source(long_name);
    if (!short_src || !long_src)
    {
        psSoundPcmCacheMB = saved_mb;
        return false;
    }
    if (!short_src->is_pcm_cache_eligible() || long_src->is_pcm_cache_eligible())
    {
        psSoundPcmCacheMB = saved_mb;
        return false;
    }

    // First emitter populates PCM cache for short_src without leaving ovf open.
    xr_vector<u8> baseline(short_src->bytes_total(), 0);
    {
        CSoundRender_Scene dummy_scene;
        CSoundRender_Emitter em(&dummy_scene);
        em.owner_data = xr_new<CSound>(short_src);
        em.fill_data(baseline.data(), 0, static_cast<u32>(baseline.size()));
        const bool ovf_was_open = (em.ovf != nullptr);
        em.owner_data->handle = nullptr;
        em.owner_data.destroy();
        if (ovf_was_open)
        {
            psSoundPcmCacheMB = saved_mb;
            return false;
        }
    }

    if (SoundRender->pcm_cache().EntryCount() != 1u)
    {
        psSoundPcmCacheMB = saved_mb;
        return false;
    }

    // Delete the .ogg file from disk: any FS.r_open / ov_read on cache hit would abort!
    if (short_os_path && short_os_path[0])
        std::remove(short_os_path);

    // Concurrent multi-thread fill_data() hits must succeed and match baseline byte-for-byte.
    std::atomic<bool> mt_ok{true};
    {
        constexpr size_t kWorkers = 4;
        std::vector<std::thread> threads;
        threads.reserve(kWorkers);
        for (size_t w = 0; w < kWorkers; ++w)
        {
            threads.emplace_back(
                [&, short_src]()
                {
                    CSoundRender_Scene local_scene;
                    for (int iter = 0; iter < 16; ++iter)
                    {
                        CSoundRender_Emitter em(&local_scene);
                        em.owner_data = xr_new<CSound>(short_src);
                        xr_vector<u8> buf(short_src->bytes_total(), 0xAA);
                        em.fill_data(buf.data(), 0, static_cast<u32>(buf.size()));
                        const bool ovf_open = (em.ovf != nullptr);
                        em.owner_data->handle = nullptr;
                        em.owner_data.destroy();
                        if (ovf_open || buf != baseline)
                        {
                            mt_ok.store(false, std::memory_order_relaxed);
                            return;
                        }
                    }
                });
        }
        for (auto& t : threads)
            t.join();
    }

    if (!mt_ok.load(std::memory_order_relaxed))
    {
        psSoundPcmCacheMB = saved_mb;
        return false;
    }

    // Long sound (> 1.5s) must bypass PCM cache and use streaming ovf.
    {
        CSoundRender_Scene dummy_scene;
        CSoundRender_Emitter em(&dummy_scene);
        em.owner_data = xr_new<CSound>(long_src);
        const u32 chunk = std::min<u32>(4096u, long_src->bytes_total());
        xr_vector<u8> buf(chunk, 0);
        em.fill_data(buf.data(), 0, chunk);
        const bool ovf_open = (em.ovf != nullptr);
        long_src->close(em.ovf);
        em.owner_data->handle = nullptr;
        em.owner_data.destroy();
        if (!ovf_open || SoundRender->pcm_cache().EntryCount() != 1u)
        {
            psSoundPcmCacheMB = saved_mb;
            return false;
        }
    }

    SoundRender->pcm_cache().Clear();
    psSoundPcmCacheMB = saved_mb;
    return SoundRender->pcm_cache().EntryCount() == 0u;
}
} // namespace xray::audio
