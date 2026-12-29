// L2 `audio` (Wave 4.5B): RAM PCM cache for short sounds (<= 1.5 s, <= 4 MiB, `snd_pcm_cache_mb`).
// Covers: cache hit without `FS.r_open` / `ov_read`, > 1.5 s bypass, LRU eviction,
// `Shutdown()` / `_clear()` format-change invalidation, and multi-thread TSan concurrency.

#include "common/temp_dir.hpp"
#include "common/xr_test.hpp"

#include "core/xrCore.h"

#include "core/VfsHooks.h"
#include "vfs/vfs.h"

#include "audio/IAudio.hpp"

#include <ogg/ogg.h>
#include <vorbis/codec.h>
#include <vorbis/vorbisenc.h>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace xray::audio
{
bool VerifySoundPcmCacheForTest(pcstr short_name, pcstr long_name, const char* short_os_path);
} // namespace xray::audio

namespace
{
using xray::audio::AudioBackend;
using xray::audio::CreateAudio;
using xray::audio::GetDefaultSoundManager;
using xray::audio::IAudio;

constexpr u32 kGameType = 0x00000100u;

struct ScopedEnvVar
{
    const char* name;
    std::string prev;
    bool had_prev{};

    ScopedEnvVar(const char* key, const char* val) : name(key)
    {
        if (const char* old = std::getenv(name))
        {
            had_prev = true;
            prev = old;
        }
        setenv(name, val, 1);
    }

    ~ScopedEnvVar()
    {
        if (had_prev)
            setenv(name, prev.c_str(), 1);
        else
            unsetenv(name);
    }
};

bool write_synthetic_ogg(const fs::path& out_path, float duration_sec, long sample_rate = 22050)
{
    vorbis_info vi;
    vorbis_info_init(&vi);
    if (vorbis_encode_init_vbr(&vi, 1, sample_rate, 0.2f) != 0)
    {
        vorbis_info_clear(&vi);
        return false;
    }

    vorbis_comment vc;
    vorbis_comment_init(&vc);
    vorbis_comment_add_tag(&vc, "ENCODER", "openxray_audio_pcm_cache_test");

    vorbis_dsp_state vd;
    vorbis_block vb;
    if (vorbis_analysis_init(&vd, &vi) != 0)
    {
        vorbis_comment_clear(&vc);
        vorbis_info_clear(&vi);
        return false;
    }
    vorbis_block_init(&vd, &vb);

    ogg_stream_state os;
    ogg_stream_init(&os, 0x12345678);

    std::ofstream out(out_path, std::ios::binary | std::ios::trunc);
    if (!out.is_open())
    {
        ogg_stream_clear(&os);
        vorbis_block_clear(&vb);
        vorbis_dsp_clear(&vd);
        vorbis_comment_clear(&vc);
        vorbis_info_clear(&vi);
        return false;
    }

    auto flush_pages = [&](bool force)
    {
        ogg_page og;
        while ((force ? ogg_stream_flush(&os, &og) : ogg_stream_pageout(&os, &og)) != 0)
        {
            out.write(reinterpret_cast<const char*>(og.header), og.header_len);
            out.write(reinterpret_cast<const char*>(og.body), og.body_len);
        }
    };

    ogg_packet hdr, hdr_comm, hdr_code;
    vorbis_analysis_headerout(&vd, &vc, &hdr, &hdr_comm, &hdr_code);
    ogg_stream_packetin(&os, &hdr);
    ogg_stream_packetin(&os, &hdr_comm);
    ogg_stream_packetin(&os, &hdr_code);
    flush_pages(true);

    const long total_samples = static_cast<long>(duration_sec * static_cast<float>(sample_rate));
    constexpr long kChunk = 1024;
    long written = 0;
    while (written < total_samples)
    {
        const long n = std::min(kChunk, total_samples - written);
        float** buffer = vorbis_analysis_buffer(&vd, static_cast<int>(n));
        for (long i = 0; i < n; ++i)
        {
            const float t = static_cast<float>(written + i) / static_cast<float>(sample_rate);
            buffer[0][i] = 0.25f * std::sin(2.0f * 3.14159265f * 440.0f * t);
        }
        vorbis_analysis_wrote(&vd, static_cast<int>(n));
        written += n;

        while (vorbis_analysis_blockout(&vd, &vb) == 1)
        {
            vorbis_analysis(&vb, nullptr);
            vorbis_bitrate_addblock(&vb);
            ogg_packet op;
            while (vorbis_bitrate_flushpacket(&vd, &op) != 0)
            {
                ogg_stream_packetin(&os, &op);
                flush_pages(false);
            }
        }
    }

    vorbis_analysis_wrote(&vd, 0);
    while (vorbis_analysis_blockout(&vd, &vb) == 1)
    {
        vorbis_analysis(&vb, nullptr);
        vorbis_bitrate_addblock(&vb);
        ogg_packet op;
        while (vorbis_bitrate_flushpacket(&vd, &op) != 0)
        {
            ogg_stream_packetin(&os, &op);
            flush_pages(false);
        }
    }
    flush_pages(true);

    ogg_stream_clear(&os);
    vorbis_block_clear(&vb);
    vorbis_dsp_clear(&vd);
    vorbis_comment_clear(&vc);
    vorbis_info_clear(&vi);
    return out.good();
}

void test_pcm_cache()
{
    ScopedEnvVar driver_guard("ALSOFT_DRIVERS", "null");

    xr_test::TempDir root("audio_pcm_cache");
    CHECK(root.ok());
    if (!root.ok())
        return;

    fs::create_directories(root.path() / "gamedata" / "levels");
    fs::create_directories(root.path() / "gamedata" / "sounds");
    fs::create_directories(root.path() / "gamedata" / "configs" / "audio");
    fs::create_directories(root.path() / "appdata" / "logs");

    xr_test::WriteFile(root.path() / "fsgame.ltx", "$arch_dir$ = false| false| $fs_root$\r\n"
                                                   "$game_data$ = false| true| $fs_root$| gamedata\\\r\n"
                                                   "$level$ = false| false| $game_data$| levels\\\r\n"
                                                   "$game_sounds$ = true| true| $game_data$| sounds\\\r\n"
                                                   "$game_config$ = true| false| $game_data$| configs\\\r\n"
                                                   "$app_data_root$ = false| false| $fs_root$| appdata\\\r\n"
                                                   "$logs$ = true| false| $app_data_root$| logs\\\r\n");

    const fs::path short_path = root.path() / "gamedata" / "sounds" / "short_hit.ogg";
    const fs::path short_play_path = root.path() / "gamedata" / "sounds" / "short_play.ogg";
    const fs::path long_path = root.path() / "gamedata" / "sounds" / "long_stream.ogg";

    CHECK(write_synthetic_ogg(short_path, 0.25f));
    CHECK(write_synthetic_ogg(short_play_path, 0.30f));
    CHECK(write_synthetic_ogg(long_path, 1.80f));

    const std::string fsgame = (root.path() / "fsgame.ltx").string();
    xray::vfs::RegisterCoreHooks();
    Core.Initialize("audio_pcm_cache", "", /*init_fs=*/true, fsgame.c_str());

    CHECK_EQ(psSoundPcmCacheMB, 48);

    std::unique_ptr<IAudio> audio = CreateAudio(AudioBackend::OpenAL);
    CHECK(audio != nullptr);
    if (audio)
    {
        audio->EnumerateDevices();
        if (audio->IsSoundEnabled())
            audio->Initialize();

        if (!audio->IsSoundEnabled())
        {
            std::cout << "audio_pcm_cache: OpenAL null driver unavailable; skipping live device checks\n";
        }
        else
        {
            CHECK(xray::audio::VerifySoundPcmCacheForTest("short_hit", "long_stream", short_path.string().c_str()));

            // End-to-end ref_sound playback + dispatch_prefill() + format toggle across Shutdown/Initialize.
            ISoundManager* manager = audio->GetSoundManager();
            CHECK(manager != nullptr);
            ISoundScene* scene = manager ? manager->create_scene() : nullptr;
            CHECK(scene != nullptr);
            if (manager && scene)
            {
                DefaultSoundScene = scene;
                const Fvector P{0.f, 0.f, 0.f}, D{0.f, 0.f, 1.f}, N{0.f, 1.f, 0.f}, R{1.f, 0.f, 0.f};

                ref_sound s1;
                CHECK(s1.create("short_play", st_Effect, kGameType));
                s1.play(nullptr, sm_2D);
                for (int i = 0; i < 4; ++i)
                {
                    manager->update(P, D, N, R);
                    manager->render();
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                s1.stop();
                manager->update(P, D, N, R);
                s1.destroy();

                // Delete short_play.ogg on disk, then play again from PCM cache!
                std::error_code ec;
                fs::remove(short_play_path, ec);

                ref_sound s2;
                CHECK(s2.create("short_play", st_Effect, kGameType));
                s2.play(nullptr, sm_2D);
                for (int i = 0; i < 4; ++i)
                {
                    manager->update(P, D, N, R);
                    manager->render();
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                s2.stop();
                manager->update(P, D, N, R);
                s2.destroy();

                DefaultSoundScene = nullptr;
                manager->destroy_scene(scene);
            }
        }

        // Verify Shutdown() -> Initialize() with toggled Float32 flag clears PCM cache cleanly.
        audio->Shutdown();
        CHECK(GetDefaultSoundManager() == nullptr);

        const BOOL prev_float = psSoundFlags.test(ss_UseFloat32);
        psSoundFlags.set(ss_UseFloat32, !prev_float);
        audio->EnumerateDevices();
        if (audio->IsSoundEnabled())
        {
            audio->Initialize();
            ISoundManager* manager2 = audio->GetSoundManager();
            if (manager2)
            {
                ref_sound long_after_restart;
                CHECK(long_after_restart.create("long_stream", st_Effect, kGameType));
                long_after_restart.destroy();
            }
        }
        psSoundFlags.set(ss_UseFloat32, prev_float);
        audio->Shutdown();
        audio.reset();
    }

    Core._destroy();
    CHECK(xr_FS == nullptr);
}
} // namespace

int main()
{
    Core.Initialize("audio_pcm_cache", "", /*init_fs=*/false);
    Core._destroy();

    test_pcm_cache();
    return xr_test::finish("audio_pcm_cache");
}
