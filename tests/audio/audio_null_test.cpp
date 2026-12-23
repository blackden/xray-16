// L2 `audio` (M3.2 #34): AudioBackend::Null service lifecycle without any OpenAL device.
//
// Covers: backend selection from the command line, AudioCapabilities defaults, the
// IAudio lifecycle (EnumerateDevices → Initialize → Shutdown, idempotent), ISoundManager scenes,
// `ref_sound` create / play / stop / clone / destroy through the null backend, and the
// late-release rule: a `ref_sound` released after IAudio::Shutdown() — or after the IAudio
// object itself is gone — is a no-op, not a use-after-free (ASan preset checks the latter).

#include "common/xr_test.hpp"

#include "core/xrCore.h"

#include "audio/IAudio.hpp"

#include <memory>
#include <string>

namespace
{
using xray::audio::AudioBackend;
using xray::audio::AudioCapabilities;
using xray::audio::AudioStats;
using xray::audio::CreateAudio;
using xray::audio::DescribeDegradation;
using xray::audio::GetDefaultSoundManager;
using xray::audio::IAudio;
using xray::audio::SelectAudioBackend;

constexpr u32 kGameType = 0x00000100u; // arbitrary non-zero AI sound type

bool Contains(const std::string& haystack, const char* needle)
{
    return haystack.find(needle) != std::string::npos;
}

struct StatsSink final : xray::audio::IAudioStatsSink
{
    int calls{};
    AudioStats last{1.f, 1.f, 1, 1, 1};
    void OnAudioStats(const AudioStats& stats) override
    {
        ++calls;
        last = stats;
    }
};

void test_select_backend()
{
    CHECK(SelectAudioBackend(nullptr) == AudioBackend::OpenAL);
    CHECK(SelectAudioBackend("") == AudioBackend::OpenAL);
    CHECK(SelectAudioBackend("-fsltx fsgame.ltx") == AudioBackend::OpenAL);
    CHECK(SelectAudioBackend("-nosound") == AudioBackend::Null);
    CHECK(SelectAudioBackend("-fsltx x -headless") == AudioBackend::Null);
    CHECK(SelectAudioBackend("-platform null") == AudioBackend::Null);
    CHECK(SelectAudioBackend("-platform  null -fsltx x") == AudioBackend::Null);
    CHECK(SelectAudioBackend("-platform nullish") == AudioBackend::OpenAL);
    CHECK(SelectAudioBackend("-platform linux") == AudioBackend::OpenAL);

    CHECK_STR(xray::audio::BackendName(AudioBackend::Null), "null");
    CHECK_STR(xray::audio::BackendName(AudioBackend::OpenAL), "openal");
}

void test_capabilities_defaults()
{
    const AudioCapabilities caps;
    CHECK(caps.present == false);
    CHECK(caps.efx_active == false);
    CHECK(caps.hrtf_active == false);
    CHECK_EQ(caps.hrtf_status, xray::audio::hrtf_status_unknown);
    CHECK(caps.device_name.empty());

    // OpenAL backend that never enumerated: no core, no device opened, no OpenAL call made.
    const std::unique_ptr<IAudio> openal = CreateAudio(AudioBackend::OpenAL);
    CHECK(openal != nullptr);
    if (openal)
    {
        CHECK(openal->GetBackend() == AudioBackend::OpenAL);
        CHECK(openal->GetSoundManager() == nullptr);
        CHECK(!openal->IsSoundEnabled());
        const AudioCapabilities idle = openal->GetCapabilities();
        CHECK(!idle.present);
        CHECK(!idle.efx_active);
        CHECK(!idle.hrtf_active);
        CHECK_EQ(idle.hrtf_status, xray::audio::hrtf_status_unknown);
        openal->Shutdown(); // never enumerated: no-op
    }
    CHECK(GetDefaultSoundManager() == nullptr);
}

void test_describe_degradation()
{
    AudioCapabilities caps;
    CHECK(Contains(DescribeDegradation(AudioBackend::Null, caps), "null backend"));
    CHECK(Contains(DescribeDegradation(AudioBackend::OpenAL, caps), "no OpenAL output device"));

    caps.present = true;
    caps.device_name = "Test Device";
    CHECK(Contains(DescribeDegradation(AudioBackend::OpenAL, caps), "EFX reverb and HRTF are inactive"));
    caps.efx_active = true;
    CHECK(Contains(DescribeDegradation(AudioBackend::OpenAL, caps), "HRTF is inactive"));
    caps.efx_active = false;
    caps.hrtf_active = true;
    CHECK(Contains(DescribeDegradation(AudioBackend::OpenAL, caps), "EFX reverb is inactive"));
    caps.efx_active = true;
    CHECK(DescribeDegradation(AudioBackend::OpenAL, caps).empty());
}

void test_null_lifecycle()
{
    std::unique_ptr<IAudio> audio = CreateAudio(AudioBackend::Null);
    CHECK(audio != nullptr);
    if (!audio)
        return;

    CHECK(audio->GetBackend() == AudioBackend::Null);
    CHECK(audio->GetSoundManager() == nullptr);
    CHECK(GetDefaultSoundManager() == nullptr);

    // Before EnumerateDevices() there is no manager: create fails cleanly.
    ref_sound early;
    CHECK(!early.create("ambient\\early", st_Effect, kGameType));
    CHECK(early._get() == nullptr);

    audio->EnumerateDevices();
    ISoundManager* manager = audio->GetSoundManager();
    CHECK(manager != nullptr);
    CHECK(GetDefaultSoundManager() == manager);
    CHECK_EQ(audio->GetDevicesList().size(), size_t{1});
    if (!audio->GetDevicesList().empty())
    {
        CHECK(audio->GetDevicesList().back().name == nullptr);
        CHECK_EQ(audio->GetDevicesList().back().id, -1);
    }

    audio->EnumerateDevices(); // idempotent: no second registration, no extra token
    CHECK(audio->GetSoundManager() == manager);
    CHECK_EQ(audio->GetDevicesList().size(), size_t{1});

    audio->Initialize();
    CHECK(!audio->IsSoundEnabled());
    const AudioCapabilities caps = audio->GetCapabilities();
    CHECK(caps.present == false);
    CHECK(caps.efx_active == false);
    CHECK(caps.hrtf_active == false);
    CHECK_EQ(caps.hrtf_status, xray::audio::hrtf_status_unknown);
    CHECK(Contains(DescribeDegradation(audio->GetBackend(), caps), "null backend"));

    StatsSink sink;
    audio->DumpStatistics(sink);
    CHECK_EQ(sink.calls, 1);
    CHECK_EQ(sink.last.rendered, 0u);
    CHECK_EQ(sink.last.simulated, 0u);
    CHECK_EQ(sink.last.events, 0u);
    audio->RefreshEnvLibrary(); // no-op on null

    if (manager)
    {
        CSound_stats stats{7, 7, 7};
        manager->statistic(&stats, nullptr);
        CHECK_EQ(stats._rendered, 0u);
        CHECK_EQ(stats._simulated, 0u);
        CHECK_EQ(stats._events, 0u);

        const Fvector P{1.f, 2.f, 3.f}, D{0.f, 0.f, 1.f}, N{0.f, 1.f, 0.f}, R{1.f, 0.f, 0.f};
        manager->update(P, D, N, R);
        manager->render();
        CHECK(manager->listener_position().similar(P));
        CHECK(!manager->i_locked());
        CHECK_EQ(manager->pause_emitters(true), 0);
    }

    audio->Shutdown();
    CHECK(audio->GetSoundManager() == nullptr);
    CHECK(GetDefaultSoundManager() == nullptr);
    CHECK(!audio->IsSoundEnabled());
    audio->Shutdown(); // idempotent

    ref_sound after;
    CHECK(!after.create("ambient\\after", st_Effect, kGameType));
    CHECK(after._get() == nullptr);

    audio.reset(); // destructor after Shutdown(): nothing left to release
    CHECK(GetDefaultSoundManager() == nullptr);
}

void test_null_scene_and_ref_sound()
{
    std::unique_ptr<IAudio> audio = CreateAudio(AudioBackend::Null);
    audio->EnumerateDevices();
    audio->Initialize();
    ISoundManager* manager = audio->GetSoundManager();
    CHECK(manager != nullptr);
    if (!manager)
        return;

    ISoundScene* scene = manager->create_scene();
    CHECK(scene != nullptr);
    if (!scene)
        return;
    DefaultSoundScene = scene;

    {
        ref_sound snd;
        CHECK(snd.create("Ambient\\Wind.ogg", st_Effect, kGameType));
        CHECK(snd._get() != nullptr);
        CHECK(snd._handle() != nullptr);
        if (snd._handle())
        {
            CHECK_STR(snd._handle()->file_name(), "ambient\\wind"); // lower case, no extension
            CHECK_EQ(snd._handle()->bytes_total(), 0u);
        }
        CHECK_EQ(snd._g_type(), static_cast<int>(kGameType));
        CHECK(snd._sound_type() == st_Effect);
        CHECK_NEAR(snd.get_length_sec(), 0.f, 0.f);

        // Null never attaches an emitter: play is accepted, feedback stays empty.
        const Fvector pos{10.f, 0.f, -5.f};
        snd.play(nullptr);
        CHECK(snd._feedback() == nullptr);
        snd.play_at_pos(nullptr, pos, sm_2D);
        snd.play_no_feedback(nullptr, sm_Looped);
        CHECK(snd._feedback() == nullptr);
        snd.set_position(pos);
        snd.set_volume(0.5f);
        snd.set_frequency(1.f);
        snd.set_range(1.f, 50.f);
        CHECK(snd.get_params() == nullptr);
        snd.stop();
        snd.stop_deferred();

        snd.attach_tail("ambient\\wind_tail.ogg");
        CHECK(snd->fn_attached[0] == shared_str("ambient\\wind_tail"));

        // Same file → same cached source; clone shares the handle.
        ref_sound same;
        CHECK(same.create("ambient\\wind", st_Music, sg_SourceType));
        CHECK(same._handle() == snd._handle());
        CHECK_EQ(same._g_type(), static_cast<int>(sg_Undefined));
        CHECK(same._sound_type() == st_Music);

        ref_sound copy;
        copy.clone(snd, st_Music, kGameType);
        CHECK(copy._handle() == snd._handle());
        CHECK(copy->fn_attached[0] == snd->fn_attached[0]);

        CHECK(scene->get_occlusion_to(pos, Fvector{0.f, 0.f, 0.f}) == 1.f);
        CSound_environment* env = nullptr;
        scene->set_environment(0, &env);
        CHECK(env != nullptr);
        CHECK(scene->get_environment(pos) == env);

        snd.destroy();
        CHECK(snd._get() == nullptr);
        CHECK(snd._feedback() == nullptr);
        snd.stop(); // empty ref_sound: no-op
        snd.play(nullptr);
    } // `same`, `copy` released while the backend is alive

    ISoundScene* second = manager->create_scene();
    CHECK(second != nullptr);
    manager->destroy_scene(second);
    CHECK(second == nullptr);

    DefaultSoundScene = nullptr;
    manager->destroy_scene(scene);
    CHECK(scene == nullptr);

    audio->Shutdown();
}

// Late release: L3/L4 statics and late game objects drop their ref_sound after the audio
// service is gone. Must be a no-op (CSound::~CSound checks the default manager).
void test_late_release_after_shutdown()
{
    std::unique_ptr<IAudio> audio = CreateAudio(AudioBackend::Null);
    audio->EnumerateDevices();
    audio->Initialize();

    auto late = std::make_unique<ref_sound>();
    auto later = std::make_unique<ref_sound>();
    ref_sound latest; // released at scope exit, after the IAudio object is destroyed
    CHECK(late->create("weapons\\shot", st_Effect, kGameType));
    CHECK(later->create("weapons\\reload", st_Effect, kGameType));
    latest.clone(*late, st_Effect, kGameType);
    CHECK(latest._get() != nullptr);

    ISoundScene* scene = audio->GetSoundManager()->create_scene();
    audio->GetSoundManager()->destroy_scene(scene);

    audio->Shutdown();
    CHECK(GetDefaultSoundManager() == nullptr);

    // Calls that stay valid on a stale ref_sound: no scene, no manager, no emitter.
    late->play(nullptr);
    late->stop();
    late->attach_tail("weapons\\shot_tail");
    CHECK(late->_feedback() == nullptr);
    CHECK_NEAR(late->get_length_sec(), 0.f, 0.f);

    late.reset(); // after Shutdown(), IAudio object still alive
    CHECK(late == nullptr);

    audio.reset(); // IAudio object gone
    later->destroy();
    CHECK(later->_get() == nullptr);
    later.reset();

    CHECK(GetDefaultSoundManager() == nullptr);
    // `latest` dies here — the last late release, nothing to crash into.
}

// clone() from a stale ref_sound: after Shutdown() the source cache is freed, so clone() must
// not read `from->handle` (sg_SourceType would call handle->game_type() on freed memory).
// `dst._get() == nullptr` is the deterministic signal; the ASan preset also catches the UAF.
void test_clone_after_shutdown()
{
    std::unique_ptr<IAudio> audio = CreateAudio(AudioBackend::Null);
    audio->EnumerateDevices();
    audio->Initialize();

    ref_sound src;
    CHECK(src.create("weapons\\shot", st_Effect, kGameType));
    {
        ref_sound alive; // control: with the backend registered clone() copies the handle
        alive.clone(src, st_Effect, sg_SourceType);
        CHECK(alive._get() != nullptr);
        CHECK(alive._handle() == src._handle());
        CHECK_EQ(alive._g_type(), static_cast<int>(sg_Undefined));
    }

    audio->Shutdown();
    CHECK(GetDefaultSoundManager() == nullptr);

    ref_sound dst;
    dst.clone(src, st_Effect, sg_SourceType); // IAudio still alive, sources freed
    CHECK(dst._get() == nullptr);
    dst.clone(src, st_Music, kGameType);
    CHECK(dst._get() == nullptr);

    audio.reset(); // IAudio object gone
    ref_sound dst2;
    dst2.clone(src, st_Effect, sg_SourceType);
    CHECK(dst2._get() == nullptr);

    ref_sound empty;
    dst2.clone(empty, st_Effect, sg_SourceType); // empty source: no-op as before
    CHECK(dst2._get() == nullptr);
    // `src` is released at scope exit after the backend is gone (late release).
}

// A second backend instance after a full shutdown registers cleanly (engine restart path).
void test_restart()
{
    for (int round = 0; round < 2; ++round)
    {
        std::unique_ptr<IAudio> audio = CreateAudio(AudioBackend::Null);
        audio->EnumerateDevices();
        CHECK(GetDefaultSoundManager() == audio->GetSoundManager());
        ref_sound snd;
        CHECK(snd.create("ambient\\restart", st_Effect, kGameType));
        audio->Shutdown();
        CHECK(GetDefaultSoundManager() == nullptr);
    }
}
} // namespace

int main()
{
    // shared_str (ref_sound::attach_tail, CSound::fn_attached) needs the string container.
    Core.Initialize("audio_null", "", /*init_fs=*/false);

    test_select_backend();
    test_capabilities_defaults();
    test_describe_degradation();
    test_null_lifecycle();
    test_null_scene_and_ref_sound();
    test_late_release_after_shutdown();
    test_clone_after_shutdown();
    test_restart();

    Core._destroy();
    return xr_test::finish("audio_null");
}
