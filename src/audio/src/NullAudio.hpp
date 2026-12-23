#pragma once

// L2 `audio` private: AudioBackend::Null — deterministic headless no-op. Zero OpenAL calls, zero
// device opens, zero file reads. Sounds are created (so L3/L4 code sees valid handles) but never
// play: no emitter is ever attached, `ref_sound::_feedback()` stays nullptr.

#include "audio/IAudio.hpp"

#include <map>
#include <memory>
#include <mutex>
#include <string>

namespace xray::audio
{
// Wave source with no data: zero length, name only.
class NullSoundSource final : public CSound_source
{
public:
    explicit NullSoundSource(std::string name) : m_name(std::move(name)) {}

    [[nodiscard]] float length_sec() const override { return 0.f; }
    [[nodiscard]] u32 game_type() const override { return sg_Undefined; }
    [[nodiscard]] pcstr file_name() const override { return m_name.c_str(); }
    [[nodiscard]] u16 channels_num() const override { return 1; }
    [[nodiscard]] u32 bytes_total() const override { return 0; }

private:
    std::string m_name;
};

class NullAudio final : public IAudio, public ISoundManager, public ISoundScene
{
public:
    NullAudio() = default;
    ~NullAudio() override;

    NullAudio(const NullAudio&) = delete;
    NullAudio& operator=(const NullAudio&) = delete;

    // IAudio
    [[nodiscard]] AudioBackend GetBackend() const noexcept override { return AudioBackend::Null; }
    void EnumerateDevices() override;
    void Initialize() override;
    void Shutdown() override;
    [[nodiscard]] ISoundManager* GetSoundManager() noexcept override;
    [[nodiscard]] bool IsSoundEnabled() const noexcept override { return false; }
    [[nodiscard]] AudioCapabilities GetCapabilities() const override;
    [[nodiscard]] const xr_vector<xr_token>& GetDevicesList() const noexcept override { return m_devices; }
    void DumpStatistics(IAudioStatsSink& sink) override;
    void RefreshEnvLibrary() override {}

    // ISoundManager
    ISoundScene* create_scene() override;
    void destroy_scene(ISoundScene*& scene) override;
    void _restart() override {}
    bool i_locked() override { return false; }
    void stop_emitters() override {}
    int pause_emitters(bool /*pauseState*/) override { return 0; }
    void set_master_volume(float /*f*/) override {}
    void update(const Fvector& P, const Fvector& D, const Fvector& N, const Fvector& R) override;
    void render() override {}
    void statistic(CSound_stats* s0, CSound_stats_ext* s1) override;
    const Fvector& listener_position() override { return m_listener; }
    void refresh_sources() override {}

    // ISoundScene (one shared scene: every create_scene() returns it)
    void play(ref_sound& S, IGameObject* O, u32 flags = 0, float delay = 0.f) override;
    void play_at_pos(ref_sound& S, IGameObject* O, const Fvector& pos, u32 flags = 0, float delay = 0.f) override;
    void play_no_feedback(ref_sound& S, IGameObject* O, u32 flags = 0, float delay = 0.f, Fvector* pos = nullptr,
                          float* vol = nullptr, float* freq = nullptr, Fvector2* range = nullptr) override;
    void stop_emitters() const override {}
    void set_handler(sound_event* /*E*/) override {}
    void set_geometry_env(IReader* /*I*/) override {}
    void set_geometry_som(IReader* /*I*/) override {}
    void set_geometry_occ(CDB::MODEL* /*M*/, const Fbox& /*aabb*/) override {}
    void set_user_env(CSound_environment* /*E*/) override {}
    void set_environment(u32 /*id*/, CSound_environment** dst_env) override;
    void set_environment_size(CSound_environment* /*src_env*/, CSound_environment** dst_env) override;
    CSound_environment* get_environment(const Fvector& /*P*/) override { return &m_environment; }
    float get_occlusion_to(const Fvector& /*hear*/, const Fvector& /*snd*/, float /*dispersion*/ = 0.2f) override
    {
        return 1.f; // not occluded
    }
    float get_occlusion(const Fvector& /*P*/, float /*R*/, Fvector* /*occ*/) override { return 1.f; }
    void object_relcase(IGameObject* /*obj*/) override {}

    // Test/diagnostic hooks: live scenes handed out, cached sources.
    [[nodiscard]] int scenes_alive() const noexcept { return m_scenes_alive; }
    [[nodiscard]] size_t sources_cached() const;

protected:
    // ISoundManager (ref_sound / CSound only)
    CSound* create(pcstr fName, esound_type sound_type, u32 game_type) override;
    void destroy(CSound& S) override;
    void attach_tail(CSound& S, pcstr fName) override;

private:
    NullSoundSource* acquire_source(pcstr name);

    bool m_registered{};
    int m_scenes_alive{};
    Fvector m_listener{};
    CSound_environment m_environment;
    xr_vector<xr_token> m_devices;

    mutable std::mutex m_sources_lock; // create() may run on loader worker threads
    std::map<std::string, std::unique_ptr<NullSoundSource>> m_sources;
};
} // namespace xray::audio
