#pragma once

#include "xrCommon/xr_unordered_map.h"

#include "xrSound/SoundRender.h"
#include "audio/SoundParams.hpp"
#include "SoundRender_Environment.h"
#include "SoundRender_Effects.h"
#include "SoundRender_Scene.h"

#include <atomic>
#include <list>
#include <memory>
#include <mutex>

enum class SoundFormat : u8;

class SoundPcmCache
{
public:
    static constexpr float kMaxDurationSec = 1.5f;
    static constexpr size_t kMaxEntryBytes = 4u * 1024u * 1024u;

    [[nodiscard]] std::shared_ptr<const xr_vector<u8>> Lookup(const xr_string& key, SoundFormat expected_format);
    void Insert(const xr_string& key, SoundFormat format, std::shared_ptr<const xr_vector<u8>> pcm, size_t max_bytes);
    void EvictToBudget(size_t max_bytes);
    void Clear();

    [[nodiscard]] size_t TotalBytes() const;
    [[nodiscard]] size_t EntryCount() const;

private:
    struct Entry
    {
        xr_string key;
        SoundFormat format{};
        std::shared_ptr<const xr_vector<u8>> pcm;
    };

    using LruList = std::list<Entry>;

    mutable std::mutex m_mutex;
    LruList m_lru;
    xr_unordered_map<xr_string, LruList::iterator> m_index;
    size_t m_total_bytes{};
};

namespace xray::audio
{
class OpenALAudio;
struct AudioStats;
} // namespace xray::audio

class CSoundRender_Core : public ISoundManager
{
protected:
    struct SoundStatistics
    {
        CStatTimer Update;
        CStatTimer Render;

        SoundStatistics() { FrameStart(); }
        void FrameStart()
        {
            Update.FrameStart();
            Render.FrameStart();
        }
        void FrameEnd()
        {
            Update.FrameEnd();
            Render.FrameEnd();
        }
    };

private:
    std::atomic<bool> isLocked{false};

public:
    struct SListener
    {
        Fvector position;
        Fvector orientation[3];

        [[nodiscard]]
        SListener ToRHS() const
        {
            return {
                {position.x, position.y, -position.z},
                {
                    {orientation[0].x, orientation[0].y, -orientation[0].z},
                    {orientation[1].x, orientation[1].y, -orientation[1].z},
                    {orientation[2].x, orientation[2].y, -orientation[2].z},
                },
            };
        }
    };

protected:
    SListener Listener;

    bool bListenerMoved{};

    CSoundRender_Environment e_current;
    CSoundRender_Environment e_target;
    SoundStatistics Stats;

public:
    xray::audio::OpenALAudio& Parent;

    bool bPresent;
    bool bReady;

    CTimer Timer;
    CTimer TimerPersistent; // time-factor is always 1.0f
    float fTimer_Value;
    float fTimer_Delta;
    float fTimerPersistent_Value;
    float fTimerPersistent_Delta;

protected:
    // Containers
    xr_vector<CSoundRender_Scene*> m_scenes;

    Lock s_sources_lock;
    xr_unordered_map<xr_string, CSoundRender_Source*> s_sources;
    Lock m_sound_params_lock;
    xray::audio::SoundParamsRegistry m_sound_params;
    bool m_sound_params_loaded{};
    SoundPcmCache m_pcm_cache;

    u32 s_emitters_u; // emitter update marker
    xr_vector<CSoundRender_Target*> s_targets;

    CSoundRender_Effects* m_effects{};
    bool m_effects_attached{}; // effect committed to the aux slot (detach() on `snd_efx 0`)

    // Filled by the device backend when it opens a device (#169 capabilities).
    bool m_hrtf_active{};
    int m_hrtf_status{-1};
    xr_string m_device_name;

public:
    bool supports_float_pcm{};

public:
    CSoundRender_Core(xray::audio::OpenALAudio& p);

    // General
    virtual void _initialize_devices_list() = 0;
    virtual void _initialize() = 0;
    virtual void _clear() = 0;

    ISoundScene* create_scene() override;
    void destroy_scene(ISoundScene*&) override;

    void _restart() override;

    // Sound interface
    CSound* create(pcstr fName, esound_type sound_type, u32 game_type) override;
    void attach_tail(CSound& S, pcstr fName) override;

    void destroy(CSound& S) override;

    void stop_emitters() override;
    int pause_emitters(bool pauseState) override;

    void set_master_volume(float f) override = 0;

    void update(const Fvector& P, const Fvector& D, const Fvector& N, const Fvector& R) override;
    void render() override;
    void statistic(CSound_stats* dest, CSound_stats_ext* ext) override;
    // Last frame's timings + counters; starts a new measurement frame.
    void collect_statistics(xray::audio::AudioStats& stats);

    // listener
    const auto& listener_params() const { return Listener; }
    const Fvector& listener_position() override { return Listener.position; }
    virtual void update_listener(const Fvector& P, const Fvector& D, const Fvector& N, const Fvector& R, float dt);

    void refresh_sources() override;

public:
    CSoundRender_Source* i_create_source(pcstr name);

    void i_destroy_source(CSoundRender_Source* S);
    void i_start(CSoundRender_Emitter* E) const;
    bool i_allow_play(const CSoundRender_Emitter* E);
    bool i_locked() override { return isLocked.load(std::memory_order_acquire); }

    void env_apply();
    void load_sound_params(bool forceReload = false);
    [[nodiscard]] Lock& sound_params_lock() noexcept { return m_sound_params_lock; }
    [[nodiscard]] const xray::audio::SoundParamsRegistry* sound_params() const noexcept { return &m_sound_params; }
    [[nodiscard]] SoundPcmCache& pcm_cache() noexcept { return m_pcm_cache; }
    [[nodiscard]] const SoundPcmCache& pcm_cache() const noexcept { return m_pcm_cache; }

    [[nodiscard]] CSoundRender_Effects* effects() const { return m_effects; }
    [[nodiscard]] bool efx_active() const;
    [[nodiscard]] bool hrtf_active() const { return m_hrtf_active; }
    [[nodiscard]] int hrtf_status() const { return m_hrtf_status; }
    [[nodiscard]] const xr_string& device_name() const { return m_device_name; }
};

extern CSoundRender_Core* SoundRender;
