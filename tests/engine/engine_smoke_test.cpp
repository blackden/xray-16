// L3 `engine` (M3.8 #40): CApplication headless lifecycle smoke test.
//  - CApplication::SelectPlatform rejects headless backends (`-platform null`, `-headless`,
//    `-dedicated`) unless `-nogame` is present.
//  - CApplication::SelectPlatform accepts `-platform null -nogame ...` and returns Backend::Null.
//  - CApplication boots against a self-contained scratch tree (`fsgame.ltx`, minimal
//    `system.ltx` with `[sound] occlusion_scale`, minimal `game.ltx`), ticks 5 frames via
//    `app.Run() == 0` with `GetNullRendererModule()`, tears down cleanly (`TryRuntime() == nullptr`,
//    `xr_FS == nullptr`, `Core.Params == nullptr`), and writes `user.ltx` and logs in `$app_data_root$`.

#include "common/temp_dir.hpp"
#include "common/xr_test.hpp"

#include "core/xrCore.h"

#include "core/Threading/TaskManager.hpp"
#include "core/_math.h"
#include "vfs/vfs.h"
#include "render/RenderBackendNull.hpp"
#include "Include/xrRender/FontRender.h"
#include "Include/xrRender/RenderFactory.h"
#include "Include/xrRender/StatGraphRender.h"

#include "xrEngine/Engine.h"
#include "xrEngine/EngineRuntime.hpp"
#include "xrEngine/EventAPI.h"
#include "xrEngine/IInputReceiver.h"
#include "xrEngine/Rain.h"
#include "xrEngine/SdlEventStorm.hpp"
#include "xrEngine/Stats.h"
#include "xrEngine/StringTable/StringTable.h"
#include "xrEngine/defines.h"
#include "xrEngine/device.h"
#include "xrEngine/x_ray.h"
#include "xrEngine/xr_input.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

extern int ps_mt_job_system;
extern void DrainWindowAndDisplayEvents(CRenderDevice& device) noexcept;

namespace
{
void build_scratch_game_tree(const fs::path& root)
{
    fs::create_directories(root / "gamedata" / "configs");
    fs::create_directories(root / "gamedata" / "shaders");
    fs::create_directories(root / "_appdata_" / "logs");
    fs::create_directories(root / "_appdata_" / "savedgames");
    fs::create_directories(root / "_appdata_" / "screenshots");

    xr_test::WriteFile(root / "fsgame.ltx", "$app_data_root$ = true| false| $fs_root$| _appdata_\\\r\n"
                                            "$arch_dir$ = false| false| $fs_root$\r\n"
                                            "$game_data$ = false| true| $fs_root$| gamedata\\\r\n"
                                            "$game_config$ = true| false| $game_data$| configs\\\r\n"
                                            "$game_shaders$ = true| true| $game_data$| shaders\\\r\n"
                                            "$logs$ = true| false| $app_data_root$| logs\\\r\n"
                                            "$screenshots$ = true| false| $app_data_root$| screenshots\\\r\n"
                                            "$game_saves$ = true| false| $app_data_root$| savedgames\\\r\n"
                                            "$downloads$ = false| false| $app_data_root$\r\n");

    // CCC_Register() reads `[sound] occlusion_scale` unconditionally from pSettings.
    xr_test::WriteFile(root / "gamedata" / "configs" / "system.ltx", "[sound]\r\n"
                                                                     "occlusion_scale = 0.5\r\n");

    // InitSettings() asserts pGameIni->section_count() > 0.
    xr_test::WriteFile(root / "gamedata" / "configs" / "game.ltx", "[game_type]\r\n");
}

bool has_log_file(const fs::path& logs_dir)
{
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(logs_dir, ec))
    {
        if (entry.is_regular_file(ec) && entry.path().extension() == ".log")
            return true;
    }
    return false;
}

void test_select_platform_requires_nogame_for_null()
{
    constexpr const char* const rejected[] = {
        "-platform null",
        "-headless",
        "-dedicated",
    };
    for (const char* const cmd : rejected)
    {
        const auto backend = CApplication::SelectPlatform(cmd);
        CHECK(!backend.has_value());
    }
}

void test_select_platform_null_with_nogame()
{
    const auto backend =
        CApplication::SelectPlatform("-platform null -nogame -nosound -max_frames 5 -fsltx fsgame.ltx");
    CHECK(backend.has_value());
    if (backend)
        CHECK(*backend == xray::platform::Backend::Null);
}

void test_select_platform_null_with_qa_headless()
{
    const auto qa_headless = CApplication::SelectPlatform("-platform null -qa_headless -qa skadovsk_door");
    CHECK(qa_headless.has_value());
    if (qa_headless)
        CHECK(*qa_headless == xray::platform::Backend::Null);

    const auto qa_only = CApplication::SelectPlatform("-platform null -qa skadovsk_door");
    CHECK(qa_only.has_value());
    if (qa_only)
        CHECK(*qa_only == xray::platform::Backend::Null);

    const auto headless_qa = CApplication::SelectPlatform("-headless -qa_headless");
    CHECK(headless_qa.has_value());
    if (headless_qa)
        CHECK(*headless_qa == xray::platform::Backend::Null);

    // Substring traps without flag boundaries must stay rejected.
    CHECK(!CApplication::SelectPlatform("-platform null -fsltx /tmp/-qa_extra/fsgame.ltx").has_value());
}

void test_application_headless_boot_and_shutdown()
{
    xr_test::TempDir root("engine_smoke");
    CHECK(root.ok());
    if (!root.ok())
        return;

    const std::string fsltx = (root.path() / "fsgame.ltx").string();
    // `-fsltx <path>` is parsed up to the first space.
    CHECK(fsltx.find(' ') == std::string::npos);

    build_scratch_game_tree(root.path());

    const std::string cmd = "-platform null -nogame -nosound -max_frames 5 -fsltx " + fsltx;
    const auto backend = CApplication::SelectPlatform(cmd.c_str());
    CHECK(backend.has_value());
    if (!backend)
        return;
    CHECK(*backend == xray::platform::Backend::Null);

    CHECK(xray::engine::TryRuntime() == nullptr);

    RendererModule* const null_module = xray::render::GetNullRendererModule();
    CHECK(null_module != nullptr);
    if (!null_module)
        return;

    const std::array<RendererModule*, 1> modules = {null_module};
    {
        CApplication app(cmd.c_str(), *backend, nullptr, std::span<RendererModule* const>{modules});

        const xray::engine::EngineContext* const runtime = xray::engine::TryRuntime();
        CHECK(runtime != nullptr);
        if (runtime)
        {
            CHECK(runtime->platform != nullptr);
            CHECK(runtime->engine != nullptr);
            CHECK(runtime->device != nullptr);
            CHECK(runtime->console != nullptr);
            CHECK(runtime->render_frontend != nullptr);
        }

        CHECK_EQ(app.Run(), 0);

        if (const xray::render::IRenderBackend* const render_backend = null_module->GetRenderBackend())
            CHECK(xray::render::GetNullBackendStats(*render_backend).ticks >= 5u);
    }

    CHECK(xray::engine::TryRuntime() == nullptr);
    CHECK(xr_FS == nullptr);
    CHECK(xr_EFS == nullptr);
    CHECK(Core.Params == nullptr);

    const fs::path user_ltx = root.path() / "_appdata_" / "user.ltx";
    CHECK(fs::exists(user_ltx));
    if (fs::exists(user_ltx))
    {
        const std::string saved = xr_test::ReadFile(user_ltx);
        CHECK(!saved.empty());
        CHECK(saved.find("renderer renderer_null") != std::string::npos);
    }

    CHECK(has_log_file(root.path() / "_appdata_" / "logs"));
}

void test_os_quit_disconnects_active_level()
{
    xr_test::TempDir root("engine_os_quit");
    CHECK(root.ok());
    if (!root.ok())
        return;

    const std::string fsltx = (root.path() / "fsgame.ltx").string();
    CHECK(fsltx.find(' ') == std::string::npos);

    build_scratch_game_tree(root.path());

    const std::string cmd = "-platform null -nogame -nosound -fsltx " + fsltx;
    const auto backend = CApplication::SelectPlatform(cmd.c_str());
    CHECK(backend.has_value());
    if (!backend)
        return;

    RendererModule* const null_module = xray::render::GetNullRendererModule();
    CHECK(null_module != nullptr);
    if (!null_module)
        return;

    struct DisconnectProbe final : public IEventReceiver
    {
        CEngine* engine{};
        EVENT e_disconnect{};
        EVENT e_quit{};
        int disconnect_count{};
        int quit_count{};
        bool saw_kernel_quit_peek{};
        bool disconnect_before_quit{};

        void OnEvent(EVENT E, u64 /*P1*/, u64 /*P2*/) override
        {
            if (E == e_disconnect)
            {
                ++disconnect_count;
                saw_kernel_quit_peek = engine && engine->Event.Peek("KERNEL:quit");
                disconnect_before_quit = (quit_count == 0);
                xray::engine::SetGameLevel(nullptr);
            }
            else if (E == e_quit)
            {
                ++quit_count;
            }
        }
    };

    const std::array<RendererModule*, 1> modules = {null_module};
    {
        CApplication app(cmd.c_str(), *backend, nullptr, std::span<RendererModule* const>{modules});

        const xray::engine::EngineContext* const runtime = xray::engine::TryRuntime();
        CHECK(runtime != nullptr);
        if (!runtime || !runtime->engine || !runtime->platform)
            return;

        DisconnectProbe probe;
        probe.engine = runtime->engine;
        probe.e_disconnect = runtime->engine->Event.Handler_Attach("KERNEL:disconnect", &probe);
        probe.e_quit = runtime->engine->Event.Handler_Attach("KERNEL:quit", &probe);

        const auto* const render_backend = null_module->GetRenderBackend();
        const std::uint64_t ticks_before =
            render_backend ? xray::render::GetNullBackendStats(*render_backend).ticks : 0;

        // Non-null sentinel (never dereferenced) simulating an active level when Cmd+Q / SDL_EVENT_QUIT arrives.
        auto* const dummy_level = reinterpret_cast<IGame_Level*>(std::uintptr_t{0x1000});
        xray::engine::SetGameLevel(dummy_level);
        runtime->platform->RequestQuit();

        CHECK_EQ(app.Run(), 0);
        CHECK_EQ(probe.disconnect_count, 1);
        CHECK_EQ(probe.quit_count, 1);
        CHECK(probe.saw_kernel_quit_peek);
        CHECK(probe.disconnect_before_quit);
        CHECK(xray::engine::GetGameLevel() == nullptr);
        if (render_backend)
            CHECK_EQ(xray::render::GetNullBackendStats(*render_backend).ticks, ticks_before + 1u);

        runtime->engine->Event.Handler_Detach(probe.e_quit, &probe);
        runtime->engine->Event.Handler_Detach(probe.e_disconnect, &probe);
    }

    CHECK(xray::engine::TryRuntime() == nullptr);
}

void test_rain_pick_and_renew_sequences_height_before_renew()
{
    struct MockDeckRainState final : public xray::render::RainState
    {
        float roof_y{-2.25f};
        float recorded_height{-1.0f};
        bool recorded_hit{false};

        bool Born(Item& /*dest*/, float /*radius*/) override { return false; }
        void Hit(Fvector& /*pos*/) override {}
        bool RayPick(const Fvector& s, const Fvector& d, float& range, collide::rq_target /*tgt*/) override
        {
            if (d.y < -1e-4f && s.y >= roof_y)
            {
                const float dist = (s.y - roof_y) / (-d.y);
                if (dist >= 0.0f && dist <= range)
                {
                    range = dist;
                    return true;
                }
            }
            return false;
        }
        void RenewItem(Item& dest, float height, bool bHit) override
        {
            recorded_height = height;
            recorded_hit = bHit;
            dest.Phit.mad(dest.P, dest.D, bHit ? height : 0.0f);
        }
        void p_free(Particle* /*P*/) override {}
    };

    // Case 1: Skadovsk 1st-floor bow-deck roof hit at y = -2.25m from y = +37.72m (max_dist = 50.0m).
    // Before explicit sequencing, Clang passed height = 50.0m before RayPick mutated it to 39.97m.
    {
        MockDeckRainState mock;
        xray::render::RainState::Item item{};
        item.P.set(120.84f, 37.72f, 184.62f);
        item.D.set(0.0f, -1.0f, 0.0f);

        CEffect_Rain::PickAndRenew(mock, item, 50.0f);
        CHECK(mock.recorded_hit);
        CHECK(std::fabs(mock.recorded_height - 39.97f) < 1e-3f);
        CHECK(std::fabs(item.Phit.y - (-2.25f)) < 1e-3f);
    }

    // Case 2: Open-air miss when max_dist = 20.0m does not reach roof_y = -2.25m.
    {
        MockDeckRainState mock;
        xray::render::RainState::Item item{};
        item.P.set(120.84f, 37.72f, 184.62f);
        item.D.set(0.0f, -1.0f, 0.0f);

        CEffect_Rain::PickAndRenew(mock, item, 20.0f);
        CHECK(!mock.recorded_hit);
        CHECK(std::fabs(mock.recorded_height - 20.0f) < 1e-3f);
    }
}

void test_phase1_read_job_queue_and_removal()
{
    const int saved_mt = ps_mt_job_system;

    struct Counter
    {
        std::atomic<int> calls{0};
        void IncA() { calls.fetch_add(1, std::memory_order_relaxed); }
        void IncB() { calls.fetch_add(10, std::memory_order_relaxed); }
        void IncC() { calls.fetch_add(100, std::memory_order_relaxed); }
    };

    xr_test::TempDir root("engine_phase1_jobs");
    CHECK(root.ok());
    if (!root.ok())
        return;

    const std::string fsltx = (root.path() / "fsgame.ltx").string();
    build_scratch_game_tree(root.path());

    const std::string cmd = "-platform null -nogame -nosound -max_frames 1 -fsltx " + fsltx;
    const auto backend = CApplication::SelectPlatform(cmd.c_str());
    CHECK(backend.has_value());
    if (!backend)
        return;

    RendererModule* const null_module = xray::render::GetNullRendererModule();
    CHECK(null_module != nullptr);
    if (!null_module)
        return;

    const std::array<RendererModule*, 1> modules = {null_module};
    {
        CApplication app(cmd.c_str(), *backend, nullptr, std::span<RendererModule* const>{modules});
        CRenderDevice& dev = xray::engine::GetDevice();
        Counter c;

        const fastdelegate::FastDelegate0<> delA(&c, &Counter::IncA);
        const fastdelegate::FastDelegate0<> delB(&c, &Counter::IncB);
        const fastdelegate::FastDelegate0<> delC(&c, &Counter::IncC);

        // remove_from_seq_parallel clears matching delegates from both seqParallel and seqPhase1Read.
        dev.seqParallel.push_back(delA);
        dev.AddPhase1ReadJob(delA);
        dev.AddPhase1ReadJob(delB);
        dev.seqParallel.push_back(delC);
        dev.remove_from_seq_parallel(delA);
        CHECK_EQ(dev.seqParallel.size(), size_t{1});
        CHECK_EQ(dev.seqPhase1Read.size(), size_t{1});

        // Serial flush under mt_job_system = 0.
        ps_mt_job_system = 0;
        CHECK(!dev.IsMtJobSystemEnabled());
        dev.AddPhase1ReadJob(delC);
        dev.FlushPhase1ReadJobs();
        CHECK(dev.seqPhase1Read.empty());
        CHECK_EQ(c.calls.load(std::memory_order_relaxed), 110);

        // Parallel flush under mt_job_system = 1.
        ps_mt_job_system = 1;
        CHECK(dev.IsMtJobSystemEnabled());
        c.calls.store(0, std::memory_order_relaxed);
        dev.AddPhase1ReadJob(delA);
        dev.AddPhase1ReadJob(delB);
        dev.AddPhase1ReadJob(delC);
        dev.FlushPhase1ReadJobs();
        CHECK(dev.seqPhase1Read.empty());
        CHECK_EQ(c.calls.load(std::memory_order_relaxed), 111);

        // Clean up remaining seqParallel entry before teardown.
        dev.remove_from_seq_parallel(delC);
        CHECK(dev.seqParallel.empty());
    }

    ps_mt_job_system = saved_mt;
}

void build_string_table_scratch_tree(const fs::path& root, bool include_macos_quit_strings)
{
    build_scratch_game_tree(root);
    xr_test::WriteFile(root / "gamedata" / "configs" / "system.ltx", "[sound]\r\n"
                                                                     "occlusion_scale = 0.5\r\n"
                                                                     "[string_table]\r\n"
                                                                     "language = eng\r\n"
                                                                     "font_prefix = _west\r\n");

    const fs::path text_dir = root / "gamedata" / "configs" / "text" / "eng";
    fs::create_directories(text_dir);

    xr_test::WriteFile(text_dir / "aaa_early.xml", "<?xml version=\"1.0\" encoding=\"windows-1251\" ?>\n"
                                                   "<string_table>\n"
                                                   "\t<string id=\"st_overlay_shared\">\n"
                                                   "\t\t<text>from_aaa_early</text>\n"
                                                   "\t</string>\n"
                                                   "</string_table>\n");

    xr_test::WriteFile(text_dir / "ui_st_mm.xml", "<?xml version=\"1.0\" encoding=\"windows-1251\" ?>\n"
                                                  "<string_table>\n"
                                                  "\t<string id=\"st_overlay_shared\">\n"
                                                  "\t\t<text>from_ui_st_mm</text>\n"
                                                  "\t</string>\n"
                                                  "\t<string id=\"st_base_only\">\n"
                                                  "\t\t<text>base_only_value</text>\n"
                                                  "\t</string>\n"
                                                  "\t<string id=\"ui_mm_quit2windows\">\n"
                                                  "\t\t<text>Quit to Windows</text>\n"
                                                  "\t</string>\n"
                                                  "\t<string id=\"ui_mm_quit_windows_message\">\n"
                                                  "\t\t<text>Do you really want to exit to Windows?</text>\n"
                                                  "\t</string>\n"
                                                  "</string_table>\n");

    xr_test::WriteFile(text_dir / "zzz_late.xml", "<?xml version=\"1.0\" encoding=\"windows-1251\" ?>\n"
                                                  "<string_table>\n"
                                                  "\t<string id=\"st_overlay_shared\">\n"
                                                  "\t\t<text>from_zzz_late</text>\n"
                                                  "\t</string>\n"
                                                  "\t<string id=\"st_late_only\">\n"
                                                  "\t\t<text>late_only_value</text>\n"
                                                  "\t</string>\n"
                                                  "</string_table>\n");

    if (include_macos_quit_strings)
    {
        xr_test::WriteFile(text_dir / "openxray.xml", "<?xml version=\"1.0\" encoding=\"windows-1251\" ?>\n"
                                                      "<string_table>\n"
                                                      "\t<string id=\"st_overlay_shared\">\n"
                                                      "\t\t<text>from_openxray_overlay</text>\n"
                                                      "\t</string>\n"
                                                      "\t<string id=\"ui_mm_quit2macos\">\n"
                                                      "\t\t<text>Quit to macOS</text>\n"
                                                      "\t</string>\n"
                                                      "\t<string id=\"ui_mm_quit_macos_message\">\n"
                                                      "\t\t<text>Do you really want to exit to macOS?</text>\n"
                                                      "\t</string>\n"
                                                      "</string_table>\n");
    }
    else
    {
        xr_test::WriteFile(text_dir / "openxray.xml", "<?xml version=\"1.0\" encoding=\"windows-1251\" ?>\n"
                                                      "<string_table>\n"
                                                      "\t<string id=\"st_overlay_shared\">\n"
                                                      "\t\t<text>from_openxray_overlay</text>\n"
                                                      "\t</string>\n"
                                                      "</string_table>\n");
    }
}

struct StringTableScopeGuard
{
    StringTableScopeGuard() { CStringTable::LanguageID = std::numeric_limits<u32>::max(); }
    ~StringTableScopeGuard()
    {
        CStringTable::Destroy();
        CStringTable::LanguageID = std::numeric_limits<u32>::max();
    }
};

void test_string_table_deterministic_overlay_order()
{
    xr_test::TempDir root("engine_string_table_order");
    CHECK(root.ok());
    if (!root.ok())
        return;

    const std::string fsltx = (root.path() / "fsgame.ltx").string();
    build_string_table_scratch_tree(root.path(), true);

    const std::string cmd = "-platform null -nogame -nosound -max_frames 1 -fsltx " + fsltx;
    const auto backend = CApplication::SelectPlatform(cmd.c_str());
    CHECK(backend.has_value());
    if (!backend)
        return;

    RendererModule* const null_module = xray::render::GetNullRendererModule();
    CHECK(null_module != nullptr);
    if (!null_module)
        return;

    const std::array<RendererModule*, 1> modules = {null_module};
    {
        CApplication app(cmd.c_str(), *backend, nullptr, std::span<RendererModule* const>{modules});
        StringTableScopeGuard st_guard;

        for (int iter = 0; iter < 5; ++iter)
        {
            CStringTable::Destroy();
            CStringTable::LanguageID = std::numeric_limits<u32>::max();
            StringTable().Init();

            // `openxray.xml` ('o') must deterministically win over `ui_st_mm.xml` ('u') and `zzz_late.xml` ('z').
            CHECK_EQ(std::string(StringTable().translate("st_overlay_shared").c_str()),
                     std::string("from_openxray_overlay"));
            CHECK_EQ(std::string(StringTable().translate("st_base_only").c_str()), std::string("base_only_value"));
            CHECK_EQ(std::string(StringTable().translate("st_late_only").c_str()), std::string("late_only_value"));
            CHECK_EQ(std::string(StringTable().translate("ui_mm_quit2macos").c_str()), std::string("Quit to macOS"));
        }
    }
}

void test_quit_label_platform_resolution()
{
    // Case A: macOS quit IDs present alongside Windows quit IDs.
    {
        xr_test::TempDir root("engine_quit_label_macos");
        CHECK(root.ok());
        if (!root.ok())
            return;

        const std::string fsltx = (root.path() / "fsgame.ltx").string();
        build_string_table_scratch_tree(root.path(), true);

        const std::string cmd = "-platform null -nogame -nosound -max_frames 1 -fsltx " + fsltx;
        const auto backend = CApplication::SelectPlatform(cmd.c_str());
        CHECK(backend.has_value());
        if (!backend)
            return;

        RendererModule* const null_module = xray::render::GetNullRendererModule();
        CHECK(null_module != nullptr);
        if (!null_module)
            return;

        const std::array<RendererModule*, 1> modules = {null_module};
        CApplication app(cmd.c_str(), *backend, nullptr, std::span<RendererModule* const>{modules});
        StringTableScopeGuard st_guard;
        StringTable().Init();

        CHECK_EQ(std::string(CStringTable::ResolvePlatformStringId("ui_mm_quit2windows", true).c_str()),
                 std::string("ui_mm_quit2macos"));
        CHECK_EQ(std::string(CStringTable::ResolvePlatformStringId("ui_mm_quit_windows_message", true).c_str()),
                 std::string("ui_mm_quit_macos_message"));
        CHECK_EQ(std::string(CStringTable::ResolvePlatformStringId("ui_mm_quit2windows", false).c_str()),
                 std::string("ui_mm_quit2windows"));
        CHECK_EQ(std::string(CStringTable::ResolvePlatformStringId("ui_mm_quit_windows_message", false).c_str()),
                 std::string("ui_mm_quit_windows_message"));
        CHECK_EQ(std::string(CStringTable::ResolvePlatformStringId("st_base_only", true).c_str()),
                 std::string("st_base_only"));

        // Apple resolution across all 4 lookup methods:
        CHECK_EQ(std::string(StringTable().translate_for_platform("ui_mm_quit2windows", true).c_str()),
                 std::string("Quit to macOS"));
        CHECK_EQ(std::string(StringTable().translate_for_platform("ui_mm_quit_windows_message", true).c_str()),
                 std::string("Do you really want to exit to macOS?"));
        CHECK_EQ(std::string(StringTable().translate_for_platform("ui_mm_quit2windows", "st_base_only", true).c_str()),
                 std::string("Quit to macOS"));
        CHECK_EQ(std::string(StringTable().translate_for_platform("st_missing_id", "ui_mm_quit2windows", true).c_str()),
                 std::string("Quit to macOS"));
        STRING_VALUE out;
        CHECK(StringTable().translate_for_platform("ui_mm_quit2windows", out, true));
        CHECK_EQ(std::string(out.c_str()), std::string("Quit to macOS"));
        CHECK(StringTable().translate_for_platform("ui_mm_quit_windows_message", out, true));
        CHECK_EQ(std::string(out.c_str()), std::string("Do you really want to exit to macOS?"));
        CHECK(StringTable().has_translation_for_platform("ui_mm_quit2windows", true));
        CHECK(StringTable().has_translation_for_platform("ui_mm_quit_windows_message", true));

        // Non-Apple platforms preserve Windows strings unchanged across all 4 lookup methods:
        CHECK_EQ(std::string(StringTable().translate_for_platform("ui_mm_quit2windows", false).c_str()),
                 std::string("Quit to Windows"));
        CHECK_EQ(std::string(StringTable().translate_for_platform("ui_mm_quit_windows_message", false).c_str()),
                 std::string("Do you really want to exit to Windows?"));
        CHECK_EQ(std::string(StringTable().translate_for_platform("ui_mm_quit2windows", "st_base_only", false).c_str()),
                 std::string("Quit to Windows"));
        CHECK_EQ(
            std::string(StringTable().translate_for_platform("st_missing_id", "ui_mm_quit2windows", false).c_str()),
            std::string("Quit to Windows"));
        CHECK(StringTable().translate_for_platform("ui_mm_quit2windows", out, false));
        CHECK_EQ(std::string(out.c_str()), std::string("Quit to Windows"));
        CHECK(StringTable().translate_for_platform("ui_mm_quit_windows_message", out, false));
        CHECK_EQ(std::string(out.c_str()), std::string("Do you really want to exit to Windows?"));
        CHECK(StringTable().has_translation_for_platform("ui_mm_quit2windows", false));
        CHECK(StringTable().has_translation_for_platform("ui_mm_quit_windows_message", false));

        // Standard API matches host platform compile target:
#ifdef XR_PLATFORM_APPLE
        CHECK_EQ(std::string(StringTable().translate("ui_mm_quit2windows").c_str()), std::string("Quit to macOS"));
        CHECK_EQ(std::string(StringTable().translate("ui_mm_quit_windows_message").c_str()),
                 std::string("Do you really want to exit to macOS?"));
#else
        CHECK_EQ(std::string(StringTable().translate("ui_mm_quit2windows").c_str()), std::string("Quit to Windows"));
        CHECK_EQ(std::string(StringTable().translate("ui_mm_quit_windows_message").c_str()),
                 std::string("Do you really want to exit to Windows?"));
#endif
    }

    // Case B: macOS quit IDs absent -> clean fallback to original Windows IDs.
    {
        xr_test::TempDir root("engine_quit_label_fallback");
        CHECK(root.ok());
        if (!root.ok())
            return;

        const std::string fsltx = (root.path() / "fsgame.ltx").string();
        build_string_table_scratch_tree(root.path(), false);

        const std::string cmd = "-platform null -nogame -nosound -max_frames 1 -fsltx " + fsltx;
        const auto backend = CApplication::SelectPlatform(cmd.c_str());
        CHECK(backend.has_value());
        if (!backend)
            return;

        RendererModule* const null_module = xray::render::GetNullRendererModule();
        CHECK(null_module != nullptr);
        if (!null_module)
            return;

        const std::array<RendererModule*, 1> modules = {null_module};
        CApplication app(cmd.c_str(), *backend, nullptr, std::span<RendererModule* const>{modules});
        StringTableScopeGuard st_guard;
        StringTable().Init();

        CHECK_EQ(std::string(StringTable().translate_for_platform("ui_mm_quit2windows", true).c_str()),
                 std::string("Quit to Windows"));
        CHECK_EQ(std::string(StringTable().translate_for_platform("ui_mm_quit_windows_message", true).c_str()),
                 std::string("Do you really want to exit to Windows?"));
        CHECK_EQ(std::string(StringTable().translate_for_platform("ui_mm_quit2windows", "st_base_only", true).c_str()),
                 std::string("Quit to Windows"));
        STRING_VALUE out;
        CHECK(StringTable().translate_for_platform("ui_mm_quit2windows", out, true));
        CHECK_EQ(std::string(out.c_str()), std::string("Quit to Windows"));
        CHECK(StringTable().has_translation_for_platform("ui_mm_quit2windows", true));
        CHECK(!StringTable().has_translation_for_platform("ui_mm_quit2macos", true));
    }
}

class MockFontRender final : public IFontRender
{
public:
    void Initialize(cpcstr /*cShader*/, cpcstr /*cTexture*/) override {}
    void SetShader() override {}
    Ivector2 GetTextureSize() override { return {128, 128}; }
    void DrawQuads(const FontVertex* /*vertices*/, u32 /*count*/) override {}
};

class MockStatGraphRender final : public IStatGraphRender
{
public:
    void Copy(IStatGraphRender& /*_in*/) override {}
    void OnDeviceCreate() override {}
    void OnDeviceDestroy() override {}
    void OnRender(xray::render::StatGraphData& /*owner*/) override {}
};

class MockStatsRenderFactory final : public IRenderFactory
{
public:
    IUISequenceVideoItem* CreateUISequenceVideoItem() override { return nullptr; }
    void DestroyUISequenceVideoItem(IUISequenceVideoItem* /*pObject*/) override {}
    IUIShader* CreateUIShader() override { return nullptr; }
    void DestroyUIShader(IUIShader* /*pObject*/) override {}
    IStatGraphRender* CreateStatGraphRender() override { return new MockStatGraphRender(); }
    void DestroyStatGraphRender(IStatGraphRender* pObject) override { delete pObject; }
#ifdef DEBUG
    IObjectSpaceRender* CreateObjectSpaceRender() override { return nullptr; }
    void DestroyObjectSpaceRender(IObjectSpaceRender* /*pObject*/) override {}
#endif
    IWallMarkArray* CreateWallMarkArray() override { return nullptr; }
    void DestroyWallMarkArray(IWallMarkArray* /*pObject*/) override {}
    IEnvironmentRender* CreateEnvironmentRender() override { return nullptr; }
    void DestroyEnvironmentRender(IEnvironmentRender* /*pObject*/) override {}
    IEnvDescriptorRender* CreateEnvDescriptorRender() override { return nullptr; }
    void DestroyEnvDescriptorRender(IEnvDescriptorRender* /*pObject*/) override {}
    IRainRender* CreateRainRender() override { return nullptr; }
    void DestroyRainRender(IRainRender* /*pObject*/) override {}
    ILensFlareRender* CreateLensFlareRender() override { return nullptr; }
    void DestroyLensFlareRender(ILensFlareRender* /*pObject*/) override {}
    IImGuiRender* CreateImGuiRender() override { return nullptr; }
    void DestroyImGuiRender(IImGuiRender* /*pObject*/) override {}
    IThunderboltRender* CreateThunderboltRender() override { return nullptr; }
    void DestroyThunderboltRender(IThunderboltRender* /*pObject*/) override {}
    IThunderboltDescRender* CreateThunderboltDescRender() override { return nullptr; }
    void DestroyThunderboltDescRender(IThunderboltDescRender* /*pObject*/) override {}
    IFlareRender* CreateFlareRender() override { return nullptr; }
    void DestroyFlareRender(IFlareRender* /*pObject*/) override {}
    IFontRender* CreateFontRender() override { return new MockFontRender(); }
    void DestroyFontRender(IFontRender* pObject) override { delete pObject; }
};

void test_stats_filtered_log_and_qpc_concurrency()
{
    xr_test::TempDir root("engine_stats_mt");
    CHECK(root.ok());
    if (!root.ok())
        return;

    build_scratch_game_tree(root.path());
    fs::create_directories(root.path() / "gamedata" / "textures");
    xr_test::WriteFile(root.path() / "fsgame.ltx", "$app_data_root$ = true| false| $fs_root$| _appdata_\\\r\n"
                                                   "$arch_dir$ = false| false| $fs_root$\r\n"
                                                   "$game_data$ = false| true| $fs_root$| gamedata\\\r\n"
                                                   "$game_config$ = true| false| $game_data$| configs\\\r\n"
                                                   "$game_shaders$ = true| true| $game_data$| shaders\\\r\n"
                                                   "$game_textures$ = true| true| $game_data$| textures\\\r\n"
                                                   "$logs$ = true| false| $app_data_root$| logs\\\r\n"
                                                   "$screenshots$ = true| false| $app_data_root$| screenshots\\\r\n"
                                                   "$game_saves$ = true| false| $app_data_root$| savedgames\\\r\n"
                                                   "$downloads$ = false| false| $app_data_root$\r\n");

    xr_test::WriteFile(root.path() / "gamedata" / "configs" / "system.ltx", "[sound]\r\n"
                                                                            "occlusion_scale = 0.5\r\n"
                                                                            "[stat_font]\r\n"
                                                                            "shader = font\r\n"
                                                                            "texture = ui_font_hud_01\r\n"
                                                                            "size = 12\r\n"
                                                                            "[hud_font_di]\r\n"
                                                                            "shader = font\r\n"
                                                                            "texture = ui_font_hud_01\r\n"
                                                                            "size = 12\r\n");

    xr_test::WriteFile(root.path() / "gamedata" / "textures" / "ui_font_hud_01.ini", "[font_size]\r\n"
                                                                                     "height = 16\r\n"
                                                                                     "width = 8\r\n"
                                                                                     "cpl = 16\r\n");

    const std::string fsltx = (root.path() / "fsgame.ltx").string();
    const std::string cmd = "-platform null -nogame -nosound -max_frames 1 -fsltx " + fsltx;
    const auto backend = CApplication::SelectPlatform(cmd.c_str());
    CHECK(backend.has_value());
    if (!backend)
        return;

    RendererModule* const null_module = xray::render::GetNullRendererModule();
    CHECK(null_module != nullptr);
    if (!null_module)
        return;

    const std::array<RendererModule*, 1> modules = {null_module};
    {
        CApplication app(cmd.c_str(), *backend, nullptr, std::span<RendererModule* const>{modules});
        xray::engine::EngineContext* const runtime = xray::engine::TryRuntime();
        CHECK(runtime != nullptr);
        if (!runtime)
            return;

        const Flags32 saved_device_flags = psDeviceFlags;
        psDeviceFlags.set(rsStatistic | rsCameraPos | rsShowFPS | rsShowFPSGraph, FALSE);

        MockStatsRenderFactory mock_factory;
        IRenderFactory* const prev_runtime_factory = runtime->render_factory;
        IRenderFactory* const prev_active_factory = xray::render::ActiveRenderFactory();
        runtime->render_factory = &mock_factory;
        xray::render::SetActiveRenderFactory(&mock_factory);

        {
            CStats stats;
            stats.OnDeviceCreate();

            CPU::qpc_counter.store(0u, std::memory_order_relaxed);
            std::atomic<u64> observed_qpc{0u};

            constexpr size_t kWorkers = 4;
            constexpr size_t kIters = 200;
            std::vector<std::thread> workers;
            workers.reserve(kWorkers);

            for (size_t tid = 0; tid < kWorkers; ++tid)
            {
                workers.emplace_back(
                    [tid]()
                    {
                        for (size_t i = 0; i < kIters; ++i)
                        {
                            Msg("! stats_mt worker %zu iter %zu", tid, i);
                            (void)CPU::QPC();
                        }
                    });
            }

            for (size_t frame = 0; frame < kIters; ++frame)
            {
                stats.Show();
                observed_qpc.fetch_add(CPU::qpc_counter.exchange(0u, std::memory_order_relaxed),
                                       std::memory_order_relaxed);
            }

            for (std::thread& w : workers)
                w.join();

            observed_qpc.fetch_add(CPU::qpc_counter.exchange(0u, std::memory_order_relaxed), std::memory_order_relaxed);
            CHECK(observed_qpc.load(std::memory_order_relaxed) >= static_cast<u64>(kWorkers * kIters));

            stats.OnDeviceDestroy();
        }

        xray::render::SetActiveRenderFactory(prev_active_factory);
        runtime->render_factory = prev_runtime_factory;
        psDeviceFlags = saved_device_flags;
    }

    CHECK(xray::engine::TryRuntime() == nullptr);
}

void test_window_deactivate_respects_always_active_task_pause()
{
    xr_test::TempDir root("engine_always_active_pause");
    CHECK(root.ok());
    if (!root.ok())
        return;

    const std::string fsltx = (root.path() / "fsgame.ltx").string();
    CHECK(fsltx.find(' ') == std::string::npos);

    build_scratch_game_tree(root.path());

    const std::string cmd = "-platform null -nogame -nosound -max_frames 1 -fsltx " + fsltx;
    const auto backend = CApplication::SelectPlatform(cmd.c_str());
    CHECK(backend.has_value());
    if (!backend)
        return;

    RendererModule* const null_module = xray::render::GetNullRendererModule();
    CHECK(null_module != nullptr);
    if (!null_module)
        return;

    const std::array<RendererModule*, 1> modules = {null_module};
    {
        CApplication app(cmd.c_str(), *backend, nullptr, std::span<RendererModule* const>{modules});
        xray::engine::EngineContext* const runtime = xray::engine::TryRuntime();
        CHECK(runtime != nullptr);
        if (!runtime || !runtime->device)
            return;

        CRenderDevice& device = *runtime->device;
        const Flags32 saved_flags = psDeviceFlags;
        struct RestoreGuard
        {
            Flags32 saved;
            ~RestoreGuard()
            {
                psDeviceFlags = saved;
                if (TaskScheduler)
                    TaskScheduler->Pause(false);
            }
        } restore_guard{saved_flags};

        // Start from focused state.
        device.OnWindowActivate(device.m_sdlWnd, true);
        CHECK(device.b_is_InFocus);
        CHECK(device.b_is_Active);

        // Case 1: rsAlwaysActive ON -> losing focus keeps b_is_Active true and MUST NOT pause TaskScheduler.
        psDeviceFlags.set(rsAlwaysActive, TRUE);
        device.OnWindowActivate(device.m_sdlWnd, false);
        CHECK(!device.b_is_InFocus);
        CHECK(device.b_is_Active);

        if (TaskScheduler && TaskScheduler->GetWorkersCount() > 1)
        {
            std::mutex m;
            std::condition_variable cv;
            bool worker_ran = false;

            Task& task = TaskManager::AddTask(
                [&]()
                {
                    std::lock_guard<std::mutex> lock(m);
                    worker_ran = true;
                    cv.notify_all();
                });

            {
                std::unique_lock<std::mutex> lock(m);
                cv.wait_for(lock, std::chrono::milliseconds(2000), [&]() { return worker_ran; });
            }
            CHECK(worker_ran);
            TaskScheduler->Wait(task);
        }

        // Case 2: rsAlwaysActive OFF -> losing focus sets b_is_Active false and pauses workers until focus returns.
        device.OnWindowActivate(device.m_sdlWnd, true);
        CHECK(device.b_is_InFocus);
        if (TaskScheduler)
            TaskScheduler->Drain();

        psDeviceFlags.set(rsAlwaysActive, FALSE);
        device.OnWindowActivate(device.m_sdlWnd, false);
        CHECK(!device.b_is_InFocus);
        CHECK(!device.b_is_Active);

        if (TaskScheduler && TaskScheduler->GetWorkersCount() > 1)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));

            std::mutex m;
            std::condition_variable cv;
            bool ran = false;

            Task& paused_task = TaskManager::AddTask(
                [&]()
                {
                    std::lock_guard<std::mutex> lock(m);
                    ran = true;
                    cv.notify_all();
                });

            {
                std::unique_lock<std::mutex> lock(m);
                cv.wait_for(lock, std::chrono::milliseconds(50), [&]() { return ran; });
            }
            CHECK(!ran);

            // Regaining focus unconditionally unpauses TaskScheduler and wakes workers.
            device.OnWindowActivate(device.m_sdlWnd, true);
            CHECK(device.b_is_InFocus);
            CHECK(device.b_is_Active);

            {
                std::unique_lock<std::mutex> lock(m);
                cv.wait_for(lock, std::chrono::milliseconds(2000), [&]() { return ran; });
            }
            CHECK(ran);
            TaskScheduler->Wait(paused_task);
        }
    }

    CHECK(xray::engine::TryRuntime() == nullptr);
}

void test_frame_phase_seq_parallel_and_reentrant_event_api()
{
    const int saved_mt = ps_mt_job_system;

    xr_test::TempDir root("engine_phase_event_api");
    CHECK(root.ok());
    if (!root.ok())
        return;

    const std::string fsltx = (root.path() / "fsgame.ltx").string();
    build_scratch_game_tree(root.path());

    const std::string cmd = "-platform null -nogame -nosound -max_frames 1 -fsltx " + fsltx;
    const auto backend = CApplication::SelectPlatform(cmd.c_str());
    CHECK(backend.has_value());
    if (!backend)
        return;

    RendererModule* const null_module = xray::render::GetNullRendererModule();
    CHECK(null_module != nullptr);
    if (!null_module)
        return;

    const std::array<RendererModule*, 1> modules = {null_module};
    {
        CApplication app(cmd.c_str(), *backend, nullptr, std::span<RendererModule* const>{modules});
        CRenderDevice& dev = xray::engine::GetDevice();
        dev.Run();

        // 1. Re-entrant CEventAPI::Defer() during OnFrame() must not invalidate the active batch or drop events,
        //    while Peek() continues seeing both remaining in-flight and newly deferred events.
        {
            struct ReentrantReceiver final : public IEventReceiver
            {
                CEventAPI* api{};
                EVENT ev_a{};
                EVENT ev_b{};
                EVENT ev_c{};
                EVENT ev_pad{};
                int a_count{};
                int b_count{};
                int c_count{};
                int pad_count{};
                bool saw_b_in_peek{};
                bool saw_c_in_peek_after_defer{};
                bool b_ran_before_c{};
                u64 c_p1{};
                u64 c_p2{};

                void OnEvent(EVENT E, u64 P1, u64 P2) override
                {
                    if (E == ev_a)
                    {
                        ++a_count;
                        saw_b_in_peek = api->Peek("TEST:REENTRANT_B");
                        api->Defer("TEST:REENTRANT_C", 42u, 99u);
                        // Force reallocation of Events_Deferred while OnFrame iterates the swapped batch.
                        for (u64 i = 0; i < 32; ++i)
                            api->Defer("TEST:REENTRANT_PAD", i, 0u);
                        saw_c_in_peek_after_defer = api->Peek("TEST:REENTRANT_C");
                    }
                    else if (E == ev_b)
                    {
                        ++b_count;
                        b_ran_before_c = (c_count == 0);
                    }
                    else if (E == ev_c)
                    {
                        ++c_count;
                        c_p1 = P1;
                        c_p2 = P2;
                    }
                    else if (E == ev_pad)
                    {
                        ++pad_count;
                    }
                }
            };

            CEventAPI api;
            ReentrantReceiver recv;
            recv.api = &api;
            recv.ev_a = api.Handler_Attach("TEST:REENTRANT_A", &recv);
            recv.ev_b = api.Handler_Attach("TEST:REENTRANT_B", &recv);
            recv.ev_c = api.Handler_Attach("TEST:REENTRANT_C", &recv);
            recv.ev_pad = api.Handler_Attach("TEST:REENTRANT_PAD", &recv);

            api.Defer("TEST:REENTRANT_A");
            api.Defer("TEST:REENTRANT_B");
            api.OnFrame();

            CHECK_EQ(recv.a_count, 1);
            CHECK_EQ(recv.b_count, 1);
            CHECK_EQ(recv.c_count, 0);
            CHECK_EQ(recv.pad_count, 0);
            CHECK(recv.saw_b_in_peek);
            CHECK(recv.saw_c_in_peek_after_defer);
            CHECK(recv.b_ran_before_c);
            CHECK(api.Peek("TEST:REENTRANT_C"));

            api.OnFrame();
            CHECK_EQ(recv.c_count, 1);
            CHECK_EQ(recv.c_p1, u64{42});
            CHECK_EQ(recv.c_p2, u64{99});
            CHECK_EQ(recv.pad_count, 32);
            CHECK(!api.Peek("TEST:REENTRANT_C"));

            api.Dump();
            api.Handler_Detach(recv.ev_pad, &recv);
            api.Handler_Detach(recv.ev_c, &recv);
            api.Handler_Detach(recv.ev_b, &recv);
            api.Handler_Detach(recv.ev_a, &recv);
            api._destroy();
        }

        // 1b. Concurrent CEventAPI::Defer() + OnFrame() vs Peek():
        //     publishing m_active_deferred atomically with batch.swap(Events_Deferred) under CS ensures
        //     a concurrent Peek() never observes a spurious false while an event is continuously queued/in-flight.
        {
            struct KeepAliveReceiver final : public IEventReceiver
            {
                CEventAPI* api{};
                EVENT ev_stay{};
                std::atomic<bool> re_defer{true};
                std::atomic<int> deliveries{0};

                void OnEvent(EVENT E, u64 /*P1*/, u64 /*P2*/) override
                {
                    if (E == ev_stay)
                    {
                        deliveries.fetch_add(1, std::memory_order_relaxed);
                        if (re_defer.load(std::memory_order_acquire))
                            api->Defer(ev_stay);
                    }
                }
            };

            CEventAPI api;
            KeepAliveReceiver recv;
            recv.api = &api;
            recv.ev_stay = api.Handler_Attach("TEST:CONCURRENT_STAY", &recv);
            api.Defer(recv.ev_stay);
            CHECK(api.Peek("TEST:CONCURRENT_STAY"));

            std::atomic<bool> start{false};
            std::atomic<bool> stop{false};
            std::atomic<u64> peek_calls{0u};
            std::atomic<u64> spurious_false{0u};

            std::thread peeker(
                [&]()
                {
                    while (!start.load(std::memory_order_acquire))
                        std::this_thread::yield();
                    while (!stop.load(std::memory_order_acquire))
                    {
                        peek_calls.fetch_add(1u, std::memory_order_relaxed);
                        if (!api.Peek("TEST:CONCURRENT_STAY"))
                            spurious_false.fetch_add(1u, std::memory_order_relaxed);
                    }
                });

            constexpr int kFrames = 2000;
            start.store(true, std::memory_order_release);
            for (int f = 0; f < kFrames; ++f)
                api.OnFrame();
            while (peek_calls.load(std::memory_order_acquire) == 0u)
                std::this_thread::yield();
            stop.store(true, std::memory_order_release);
            peeker.join();

            CHECK_EQ(recv.deliveries.load(std::memory_order_relaxed), kFrames);
            CHECK(peek_calls.load(std::memory_order_relaxed) > 0u);
            CHECK_EQ(spurious_false.load(std::memory_order_relaxed), u64{0});

            recv.re_defer.store(false, std::memory_order_release);
            api.OnFrame();
            CHECK_EQ(recv.deliveries.load(std::memory_order_relaxed), kFrames + 1);
            CHECK(!api.Peek("TEST:CONCURRENT_STAY"));

            api.Handler_Detach(recv.ev_stay, &recv);
            api._destroy();
        }

        // 2. FramePhase transitions & seqParallel batch swap safety (both MT and serial modes).
        for (const int mt_mode : {1, 0})
        {
            ps_mt_job_system = mt_mode;

            struct PhaseProbe final : public pureFrame
            {
                CRenderDevice* dev{};
                std::atomic<bool> saw_phase2{false};
                std::atomic<bool> saw_phase1{false};
                std::atomic<bool> saw_phase3_first{false};
                std::atomic<bool> saw_phase3_second{false};
                std::atomic<int> first_runs{0};
                std::atomic<int> second_runs{0};
                bool queue_phase1{true};

                void RunPhase1()
                {
                    if (dev->GetFramePhase() == CRenderDevice::FramePhase::Phase1Read)
                        saw_phase1.store(true, std::memory_order_release);
                }

                void RunParallelFirst()
                {
                    if (dev->GetFramePhase() == CRenderDevice::FramePhase::Phase3Parallel)
                        saw_phase3_first.store(true, std::memory_order_release);
                    first_runs.fetch_add(1, std::memory_order_relaxed);
                    // Re-entrant enqueue during Phase 3 must land in next frame's queue cleanly.
                    dev->AddSeqParallel(fastdelegate::FastDelegate0<>(this, &PhaseProbe::RunParallelSecond));
                }

                void RunParallelSecond()
                {
                    if (dev->GetFramePhase() == CRenderDevice::FramePhase::Phase3Parallel)
                        saw_phase3_second.store(true, std::memory_order_release);
                    second_runs.fetch_add(1, std::memory_order_relaxed);
                }

                void OnFrame() override
                {
                    if (dev->GetFramePhase() == CRenderDevice::FramePhase::Phase2Main)
                        saw_phase2.store(true, std::memory_order_release);
                    if (queue_phase1)
                    {
                        queue_phase1 = false;
                        dev->AddPhase1ReadJob(fastdelegate::FastDelegate0<>(this, &PhaseProbe::RunPhase1));
                    }
                }
            };

            PhaseProbe probe;
            probe.dev = &dev;

            CHECK(dev.GetFramePhase() == CRenderDevice::FramePhase::Idle);
            dev.seqFrame.Add(&probe);

            const fastdelegate::FastDelegate0<> del_first(&probe, &PhaseProbe::RunParallelFirst);
            const fastdelegate::FastDelegate0<> del_second(&probe, &PhaseProbe::RunParallelSecond);
            dev.AddSeqParallel(del_first);
            CHECK(dev.HasSeqParallel(del_first));

            // Frame 1: runs Phase2 -> Phase1Read -> Phase3Parallel (del_first enqueues del_second) -> Idle.
            dev.ProcessFrame();
            CHECK(dev.GetFramePhase() == CRenderDevice::FramePhase::Idle);
            CHECK(probe.saw_phase2.load(std::memory_order_acquire));
            CHECK(probe.saw_phase1.load(std::memory_order_acquire));
            CHECK(probe.saw_phase3_first.load(std::memory_order_acquire));
            CHECK_EQ(probe.first_runs.load(std::memory_order_relaxed), 1);
            CHECK_EQ(probe.second_runs.load(std::memory_order_relaxed), 0);
            CHECK(!dev.HasSeqParallel(del_first));
            CHECK(dev.HasSeqParallel(del_second));

            // Frame 2: drains del_second enqueued during Frame 1's Phase 3.
            dev.ProcessFrame();
            CHECK(dev.GetFramePhase() == CRenderDevice::FramePhase::Idle);
            CHECK(probe.saw_phase3_second.load(std::memory_order_acquire));
            CHECK_EQ(probe.second_runs.load(std::memory_order_relaxed), 1);
            CHECK(!dev.HasSeqParallel(del_second));

            dev.seqFrame.Remove(&probe);
        }
    }

    ps_mt_job_system = saved_mt;
    CHECK(xray::engine::TryRuntime() == nullptr);
}

void test_seq_parallel_and_phase1_concurrency()
{
    const int saved_mt = ps_mt_job_system;

    xr_test::TempDir root("engine_seq_phase1_mt");
    CHECK(root.ok());
    if (!root.ok())
        return;

    const std::string fsltx = (root.path() / "fsgame.ltx").string();
    build_scratch_game_tree(root.path());

    const std::string cmd = "-platform null -nogame -nosound -max_frames 1 -fsltx " + fsltx;
    const auto backend = CApplication::SelectPlatform(cmd.c_str());
    CHECK(backend.has_value());
    if (!backend)
        return;

    RendererModule* const null_module = xray::render::GetNullRendererModule();
    CHECK(null_module != nullptr);
    if (!null_module)
        return;

    const std::array<RendererModule*, 1> modules = {null_module};
    {
        CApplication app(cmd.c_str(), *backend, nullptr, std::span<RendererModule* const>{modules});
        CRenderDevice& dev = xray::engine::GetDevice();
        dev.Run();

        struct JobTarget
        {
            CRenderDevice* dev{};
            std::atomic<u64> phase1_runs{0};
            std::atomic<u64> parallel_runs{0};
            std::atomic<u64> reentrant_runs{0};

            void RunPhase1() { phase1_runs.fetch_add(1, std::memory_order_relaxed); }
            void RunParallel() { parallel_runs.fetch_add(1, std::memory_order_relaxed); }
            void RunReentrantPhase1() { reentrant_runs.fetch_add(1, std::memory_order_relaxed); }
            void RunPhase1AndRequeue()
            {
                phase1_runs.fetch_add(1, std::memory_order_relaxed);
                // Re-entrant enqueue + removal inside FlushPhase1ReadJobs must not deadlock
                // against m_phase1_read_lock (lock must be released before executing batch).
                const fastdelegate::FastDelegate0<> re_del(this, &JobTarget::RunReentrantPhase1);
                dev->AddPhase1ReadJob(re_del);
                const fastdelegate::FastDelegate0<> par_del(this, &JobTarget::RunParallel);
                dev->remove_from_seq_parallel(par_del);
            }
        };

        JobTarget target;
        target.dev = &dev;

        const fastdelegate::FastDelegate0<> del_p1(&target, &JobTarget::RunPhase1);
        const fastdelegate::FastDelegate0<> del_par(&target, &JobTarget::RunParallel);
        const fastdelegate::FastDelegate0<> del_requeue(&target, &JobTarget::RunPhase1AndRequeue);
        const fastdelegate::FastDelegate0<> del_reentrant(&target, &JobTarget::RunReentrantPhase1);

        // 1. Multi-threaded contention across AddSeqParallel, HasSeqParallel, AddPhase1ReadJob,
        //    remove_from_seq_parallel, and FlushPhase1ReadJobs (both MT and serial flush modes).
        for (const int mt_mode : {1, 0})
        {
            ps_mt_job_system = mt_mode;

            std::atomic<bool> start{false};
            std::atomic<bool> stop{false};

            constexpr size_t kProducers = 2;
            constexpr size_t kRemovers = 2;
            constexpr size_t kIters = 500;

            std::vector<std::thread> workers;
            workers.reserve(kProducers + kRemovers);

            for (size_t t = 0; t < kProducers; ++t)
            {
                workers.emplace_back(
                    [&]()
                    {
                        while (!start.load(std::memory_order_acquire))
                            std::this_thread::yield();
                        for (size_t i = 0; i < kIters; ++i)
                        {
                            dev.AddSeqParallel(del_par);
                            dev.AddPhase1ReadJob(del_p1);
                            (void)dev.HasSeqParallel(del_par);
                        }
                    });
            }

            for (size_t t = 0; t < kRemovers; ++t)
            {
                workers.emplace_back(
                    [&]()
                    {
                        while (!start.load(std::memory_order_acquire))
                            std::this_thread::yield();
                        while (!stop.load(std::memory_order_acquire))
                        {
                            (void)dev.HasSeqParallel(del_par);
                            dev.remove_from_seq_parallel(del_par);
                            dev.remove_from_seq_parallel(del_p1);
                            std::this_thread::yield();
                        }
                    });
            }

            start.store(true, std::memory_order_release);
            for (int f = 0; f < 100; ++f)
            {
                dev.FlushPhase1ReadJobs();
                if ((f % 20) == 0)
                    dev.ProcessFrame();
            }
            stop.store(true, std::memory_order_release);

            for (std::thread& w : workers)
                w.join();

            dev.FlushPhase1ReadJobs();
            dev.ProcessFrame();
            dev.remove_from_seq_parallel(del_par);
            dev.remove_from_seq_parallel(del_p1);
            CHECK(!dev.HasSeqParallel(del_par));
            CHECK(dev.seqPhase1Read.empty());
        }

        // 2. Re-entrant AddPhase1ReadJob + remove_from_seq_parallel inside a >= 16-job parallel batch.
        ps_mt_job_system = 1;
        target.phase1_runs.store(0, std::memory_order_relaxed);
        target.reentrant_runs.store(0, std::memory_order_relaxed);

        for (int i = 0; i < 16; ++i)
            dev.AddPhase1ReadJob(del_requeue);
        dev.FlushPhase1ReadJobs();
        CHECK_EQ(target.phase1_runs.load(std::memory_order_relaxed), u64{16});

        // Drain the 16 re-entrant jobs queued during the parallel batch above.
        dev.FlushPhase1ReadJobs();
        CHECK_EQ(target.reentrant_runs.load(std::memory_order_relaxed), u64{16});
        CHECK(dev.seqPhase1Read.empty());

        dev.remove_from_seq_parallel(del_requeue);
        dev.remove_from_seq_parallel(del_reentrant);
        CHECK(dev.seqParallel.empty());
        CHECK(dev.seqPhase1Read.empty());
    }

    ps_mt_job_system = saved_mt;
    CHECK(xray::engine::TryRuntime() == nullptr);
}

void test_frame_pacer_and_slack_policies()
{
    // 1. 5 Hz throttling exclusions (-platform null, -qa_headless, -qa, -golden).
    CHECK(CRenderDevice::IsBackgroundThrottleExcluded("-platform null -nogame", false));
    CHECK(CRenderDevice::IsBackgroundThrottleExcluded("-qa_headless -qa skadovsk_door", false));
    CHECK(CRenderDevice::IsBackgroundThrottleExcluded("-qa skadovsk_door", false));
    CHECK(CRenderDevice::IsBackgroundThrottleExcluded("-golden verify:golden_01_zaton_day", false));
    CHECK(CRenderDevice::IsBackgroundThrottleExcluded("", true));

    // Normal windowed runs and substring traps must NOT be excluded.
    CHECK(!CRenderDevice::IsBackgroundThrottleExcluded("-renderer renderer_sdl_gpu", false));
    CHECK(!CRenderDevice::IsBackgroundThrottleExcluded("-fsltx /tmp/-qa_extra/fsgame.ltx", false));

    // 2. Effective frame period: ps_fps_limit >= 501 is uncapped, VSync paces to display refresh.
    constexpr u64 k60Hz = 16'666'667ULL;
    constexpr u64 k120Hz = 8'333'333ULL;

    // Uncapped + no VSync -> 0 period, 0 slack.
    CHECK_EQ(CRenderDevice::ComputeEffectiveFramePeriodNs(501, 60, false, true, false, k60Hz), u64{0});
    CHECK_EQ(CRenderDevice::ComputeFrameSlackNs(0ULL, 5'000'000ULL), u64{0});

    // Uncapped + VSync -> display refresh period (16.667 ms at 60 Hz, 8.333 ms at 120 Hz).
    CHECK_EQ(CRenderDevice::ComputeEffectiveFramePeriodNs(501, 60, false, true, true, k60Hz), k60Hz);
    CHECK_EQ(CRenderDevice::ComputeEffectiveFramePeriodNs(501, 60, false, true, true, k120Hz), k120Hz);
    CHECK_EQ(CRenderDevice::ComputeEffectiveFramePeriodNs(501, 60, false, true, true, 0ULL),
             CRenderDevice::kDefaultRefreshPeriodNs);

    // 30 FPS cap + VSync 60 Hz -> max(33.333 ms, 16.667 ms) = 33.333 ms.
    CHECK_EQ(CRenderDevice::ComputeEffectiveFramePeriodNs(30, 60, false, true, true, k60Hz), u64{33'333'333});

    // Paused / menu uses ps_fps_limit_in_menu.
    CHECK_EQ(CRenderDevice::ComputeEffectiveFramePeriodNs(501, 60, true, true, false, k60Hz), u64{16'666'666});
    CHECK_EQ(CRenderDevice::ComputeEffectiveFramePeriodNs(501, 60, false, false, false, k60Hz), u64{16'666'666});

    // 3. Frame slack calculation (previous frame work vs effective period).
    CHECK_EQ(CRenderDevice::ComputeFrameSlackNs(k60Hz, 6'666'667ULL), u64{10'000'000});
    CHECK_EQ(CRenderDevice::ComputeFrameSlackNs(k60Hz, 20'000'000ULL), u64{0});
}

void test_controller_stick_vertical_sensitivity_parity()
{
    CHECK_NEAR(psControllerStickSensX, 0.12f, 1e-6f);
    CHECK_NEAR(psControllerStickSensY, 0.16f, 1e-6f);
    // CActor::OnAxisMove multiplies vertical stick deflection by 3/4 (0.75).
    CHECK_NEAR(psControllerStickSensY * 0.75f, psControllerStickSensX, 1e-6f);
}

void test_sdl_event_queue_drain_and_input_transition_guard()
{
    auto pushEvent = [](SDL_Event ev)
    { CHECK_EQ(SDL_PeepEvents(&ev, 1, SDL_ADDEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST), 1); };
    auto pushType = [&](Uint32 type)
    {
        SDL_Event ev{};
        ev.type = type;
        pushEvent(ev);
    };

    // Part A: DrainUnhandledSdlEvents() contract without video/window dependencies.
    {
        const bool wasEventsInit = SDL_WasInit(SDL_INIT_EVENTS) != 0;
        if (!wasEventsInit)
            CHECK(SDL_InitSubSystem(SDL_INIT_EVENTS));

        struct SdlEventsGuard
        {
            bool quit;
            ~SdlEventsGuard()
            {
                SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
                if (quit)
                    SDL_QuitSubSystem(SDL_INIT_EVENTS);
            }
        } guard{!wasEventsInit};

        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

        // Unhandled non-input event types that previously leaked to 65,535 entries.
        pushType(SDL_EVENT_LOW_MEMORY);
        pushType(SDL_EVENT_KEYBOARD_ADDED);
        pushType(SDL_EVENT_MOUSE_ADDED);
        pushType(SDL_EVENT_JOYSTICK_AXIS_MOTION);
        pushType(SDL_EVENT_JOYSTICK_UPDATE_COMPLETE);
        pushType(SDL_EVENT_GAMEPAD_UPDATE_COMPLETE);
        pushType(SDL_EVENT_GAMEPAD_STEAM_HANDLE_UPDATED);
        pushType(SDL_EVENT_FINGER_DOWN);
        pushType(SDL_EVENT_SENSOR_UPDATE);
        pushType(SDL_EVENT_USER);

        // Input ranges (preserved when drain_input_ranges == false, drained when true).
        pushType(SDL_EVENT_KEY_DOWN);
        pushType(SDL_EVENT_MOUSE_MOTION);
        pushType(SDL_EVENT_GAMEPAD_BUTTON_DOWN);
        pushType(SDL_EVENT_GAMEPAD_SENSOR_UPDATE);

        // System/hotplug events that must NEVER be flushed.
        pushType(SDL_EVENT_QUIT);
        pushType(SDL_EVENT_TERMINATING);
        pushType(SDL_EVENT_DISPLAY_ADDED);
        pushType(SDL_EVENT_WINDOW_RESIZED);
        pushType(SDL_EVENT_GAMEPAD_ADDED);

        DrainUnhandledSdlEvents(false);

        CHECK(!SDL_HasEvent(SDL_EVENT_LOW_MEMORY));
        CHECK(!SDL_HasEvent(SDL_EVENT_KEYBOARD_ADDED));
        CHECK(!SDL_HasEvent(SDL_EVENT_MOUSE_ADDED));
        CHECK(!SDL_HasEvent(SDL_EVENT_JOYSTICK_AXIS_MOTION));
        CHECK(!SDL_HasEvent(SDL_EVENT_JOYSTICK_UPDATE_COMPLETE));
        CHECK(!SDL_HasEvent(SDL_EVENT_GAMEPAD_UPDATE_COMPLETE));
        CHECK(!SDL_HasEvent(SDL_EVENT_GAMEPAD_STEAM_HANDLE_UPDATED));
        CHECK(!SDL_HasEvent(SDL_EVENT_FINGER_DOWN));
        CHECK(!SDL_HasEvent(SDL_EVENT_SENSOR_UPDATE));
        CHECK(!SDL_HasEvent(SDL_EVENT_USER));

        CHECK(SDL_HasEvent(SDL_EVENT_KEY_DOWN));
        CHECK(SDL_HasEvent(SDL_EVENT_MOUSE_MOTION));
        CHECK(SDL_HasEvent(SDL_EVENT_GAMEPAD_BUTTON_DOWN));
        CHECK(SDL_HasEvent(SDL_EVENT_GAMEPAD_SENSOR_UPDATE));

        CHECK(SDL_HasEvent(SDL_EVENT_QUIT));
        CHECK(SDL_HasEvent(SDL_EVENT_TERMINATING));
        CHECK(SDL_HasEvent(SDL_EVENT_DISPLAY_ADDED));
        CHECK(SDL_HasEvent(SDL_EVENT_WINDOW_RESIZED));
        CHECK(SDL_HasEvent(SDL_EVENT_GAMEPAD_ADDED));

        DrainUnhandledSdlEvents(true);

        CHECK(!SDL_HasEvent(SDL_EVENT_KEY_DOWN));
        CHECK(!SDL_HasEvent(SDL_EVENT_MOUSE_MOTION));
        CHECK(!SDL_HasEvent(SDL_EVENT_GAMEPAD_BUTTON_DOWN));
        CHECK(!SDL_HasEvent(SDL_EVENT_GAMEPAD_SENSOR_UPDATE));

        CHECK(SDL_HasEvent(SDL_EVENT_QUIT));
        CHECK(SDL_HasEvent(SDL_EVENT_TERMINATING));
        CHECK(SDL_HasEvent(SDL_EVENT_DISPLAY_ADDED));
        CHECK(SDL_HasEvent(SDL_EVENT_WINDOW_RESIZED));
        CHECK(SDL_HasEvent(SDL_EVENT_GAMEPAD_ADDED));
    }

    // Part B: CInput transition guard and multi-batch KeyUpdate / MouseUpdate / ControllerUpdate draining.
    {
        xr_test::TempDir root("engine_sdl_input_guard");
        CHECK(root.ok());
        if (!root.ok())
            return;

        const std::string fsltx = (root.path() / "fsgame.ltx").string();
        build_scratch_game_tree(root.path());

        const std::string cmd = "-platform null -nogame -nosound -max_frames 1 -fsltx " + fsltx;
        const auto backend = CApplication::SelectPlatform(cmd.c_str());
        CHECK(backend.has_value());
        if (!backend)
            return;

        RendererModule* const null_module = xray::render::GetNullRendererModule();
        CHECK(null_module != nullptr);
        if (!null_module)
            return;

        const bool wasEventsInit = SDL_WasInit(SDL_INIT_EVENTS) != 0;
        const bool wasGamepadInit = SDL_WasInit(SDL_INIT_GAMEPAD) != 0;
        CHECK(SDL_InitSubSystem(SDL_INIT_EVENTS | SDL_INIT_GAMEPAD));

        struct SdlSubsystemGuard
        {
            bool quit_gamepad;
            bool quit_events;
            ~SdlSubsystemGuard()
            {
                SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
                if (quit_gamepad)
                    SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
                if (quit_events)
                    SDL_QuitSubSystem(SDL_INIT_EVENTS);
            }
        } sdl_guard{!wasGamepadInit, !wasEventsInit};

        const std::array<RendererModule*, 1> modules = {null_module};
        CApplication app(cmd.c_str(), *backend, nullptr, std::span<RendererModule* const>{modules});
        CInput* const input = xray::engine::GetInput();
        CHECK(input != nullptr);
        if (!input)
            return;

        struct ProbeReceiver final : public IInputReceiver
        {
            int key_press_count{};
            int key_release_count{};
            int mouse_press_count{};
            int mouse_release_count{};
            int controller_button_a_press{};
            int controller_button_a_release{};
            int controller_axis_right_press{};
            int controller_axis_right_release{};

            void IR_OnKeyboardPress(int /*dik*/) override { ++key_press_count; }
            void IR_OnKeyboardRelease(int /*dik*/) override { ++key_release_count; }
            void IR_OnMousePress(int /*btn*/) override { ++mouse_press_count; }
            void IR_OnMouseRelease(int /*btn*/) override { ++mouse_release_count; }
            void IR_OnControllerPress(int dik, const ControllerAxisState& /*state*/) override
            {
                if (dik == XR_CONTROLLER_BUTTON_A)
                    ++controller_button_a_press;
                else if (dik == XR_CONTROLLER_AXIS_RIGHT)
                    ++controller_axis_right_press;
            }
            void IR_OnControllerRelease(int dik, const ControllerAxisState& /*state*/) override
            {
                if (dik == XR_CONTROLLER_BUTTON_A)
                    ++controller_button_a_release;
                else if (dik == XR_CONTROLLER_AXIS_RIGHT)
                    ++controller_axis_right_release;
            }
        } probe;

        input->iCapture(&probe);
        struct CaptureGuard
        {
            CInput* in;
            IInputReceiver* recv;
            ~CaptureGuard() { in->iRelease(recv); }
        } capture_guard{input, &probe};

        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

        // 1. Transition guard: SetCurrentInputType(Controller) only flushes on real transition.
        input->SetCurrentInputType(CInput::Controller);
        CHECK(input->IsCurrentInputTypeController());

        pushType(SDL_EVENT_GAMEPAD_SENSOR_UPDATE);
        input->SetCurrentInputType(CInput::Controller);
        CHECK(SDL_HasEvent(SDL_EVENT_GAMEPAD_SENSOR_UPDATE));

        input->SetCurrentInputType(CInput::KeyboardMouse);
        CHECK(input->IsCurrentInputTypeKeyboardMouse());
        CHECK(!SDL_HasEvent(SDL_EVENT_GAMEPAD_SENSOR_UPDATE));

        // 2. KeyUpdate() batch loop: > 64 events ending with KEY_UP must consume trailing KEY_UP.
        for (int i = 0; i < 70; ++i)
        {
            SDL_Event ev{};
            ev.type = SDL_EVENT_KEY_DOWN;
            ev.key.scancode = SDL_SCANCODE_A;
            ev.key.repeat = false;
            pushEvent(ev);
        }
        {
            SDL_Event ev{};
            ev.type = SDL_EVENT_KEY_UP;
            ev.key.scancode = SDL_SCANCODE_A;
            pushEvent(ev);
        }
        pushType(SDL_EVENT_KEYBOARD_ADDED);

        input->KeyUpdate();
        CHECK_EQ(probe.key_press_count, 70);
        CHECK_EQ(probe.key_release_count, 1);
        CHECK(!input->iGetAsyncKeyState(SDL_SCANCODE_A));
        CHECK_EQ(SDL_PeepEvents(nullptr, 0, SDL_PEEKEVENT, SDL_EVENT_KEY_DOWN, SDL_EVENT_KEYMAP_CHANGED), 0);
        CHECK(!SDL_HasEvent(SDL_EVENT_KEYBOARD_ADDED));

        // 3. MouseUpdate() batch loop: > 256 events ending with MOUSE_BUTTON_UP must consume trailing release.
        for (int i = 0; i < 260; ++i)
        {
            SDL_Event ev{};
            ev.type = SDL_EVENT_MOUSE_MOTION;
            ev.motion.xrel = 1.0f;
            pushEvent(ev);
        }
        {
            SDL_Event ev{};
            ev.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
            ev.button.button = SDL_BUTTON_LEFT;
            pushEvent(ev);
        }
        {
            SDL_Event ev{};
            ev.type = SDL_EVENT_MOUSE_BUTTON_UP;
            ev.button.button = SDL_BUTTON_LEFT;
            pushEvent(ev);
        }
        pushType(SDL_EVENT_MOUSE_ADDED);

        input->MouseUpdate();
        CHECK_EQ(probe.mouse_press_count, 1);
        CHECK_EQ(probe.mouse_release_count, 1);
        CHECK(!input->iGetAsyncKeyState(MOUSE_1));
        CHECK_EQ(SDL_PeepEvents(nullptr, 0, SDL_PEEKEVENT, SDL_EVENT_MOUSE_MOTION, SDL_EVENT_MOUSE_WHEEL), 0);
        CHECK(!SDL_HasEvent(SDL_EVENT_MOUSE_ADDED));

        // 4. ControllerUpdate() when no gamepad is attached flushes joystick + gamepad input/tail ranges.
        if (!input->IsControllerAvailable())
        {
            pushType(SDL_EVENT_JOYSTICK_AXIS_MOTION);
            pushType(SDL_EVENT_GAMEPAD_AXIS_MOTION);
            pushType(SDL_EVENT_GAMEPAD_BUTTON_UP);
            pushType(SDL_EVENT_GAMEPAD_TOUCHPAD_DOWN);
            pushType(SDL_EVENT_GAMEPAD_SENSOR_UPDATE);
            pushType(SDL_EVENT_GAMEPAD_UPDATE_COMPLETE);
            pushType(SDL_EVENT_GAMEPAD_STEAM_HANDLE_UPDATED);

            input->ControllerUpdate();
            CHECK(!SDL_HasEvent(SDL_EVENT_JOYSTICK_AXIS_MOTION));
            CHECK(!SDL_HasEvent(SDL_EVENT_GAMEPAD_AXIS_MOTION));
            CHECK(!SDL_HasEvent(SDL_EVENT_GAMEPAD_BUTTON_UP));
            CHECK(!SDL_HasEvent(SDL_EVENT_GAMEPAD_TOUCHPAD_DOWN));
            CHECK(!SDL_HasEvent(SDL_EVENT_GAMEPAD_SENSOR_UPDATE));
            CHECK(!SDL_HasEvent(SDL_EVENT_GAMEPAD_UPDATE_COMPLETE));
            CHECK(!SDL_HasEvent(SDL_EVENT_GAMEPAD_STEAM_HANDLE_UPDATED));
        }

        // 5. Sole controller disconnect mid-hold must release held buttons/axes and clear controllerState.
        {
            SDL_VirtualJoystickDesc vdesc{};
            SDL_INIT_INTERFACE(&vdesc);
            vdesc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
            vdesc.naxes = SDL_GAMEPAD_AXIS_COUNT;
            vdesc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
            vdesc.button_mask = (1u << SDL_GAMEPAD_BUTTON_SOUTH);
            vdesc.axis_mask = (1u << SDL_GAMEPAD_AXIS_LEFTX) | (1u << SDL_GAMEPAD_AXIS_LEFTY) |
                              (1u << SDL_GAMEPAD_AXIS_RIGHTX) | (1u << SDL_GAMEPAD_AXIS_RIGHTY);
            vdesc.name = "OpenXRay Virtual Gamepad";

            const SDL_JoystickID vid = SDL_AttachVirtualJoystick(&vdesc);
            CHECK(vid != 0);
            if (vid != 0)
            {
                struct VirtualJoyGuard
                {
                    SDL_JoystickID id;
                    bool detached{false};
                    ~VirtualJoyGuard()
                    {
                        if (!detached && id != 0)
                            SDL_DetachVirtualJoystick(id);
                    }
                } vjoy_guard{vid};

                SDL_PumpEvents();
                input->ControllerUpdate();
                CHECK(input->IsControllerAvailable());

                SDL_Gamepad* const gamepad = SDL_GetGamepadFromID(vid);
                CHECK(gamepad != nullptr);
                SDL_Joystick* const vjoy = gamepad ? SDL_GetGamepadJoystick(gamepad) : nullptr;
                CHECK(vjoy != nullptr);

                if (vjoy)
                {
                    CHECK(SDL_SetJoystickVirtualButton(vjoy, SDL_GAMEPAD_BUTTON_SOUTH, true));
                    CHECK(SDL_SetJoystickVirtualAxis(vjoy, SDL_GAMEPAD_AXIS_RIGHTX, 32767));
                    SDL_PumpEvents();
                    input->ControllerUpdate();

                    CHECK(input->IsCurrentInputTypeController());
                    CHECK(input->iGetAsyncKeyState(XR_CONTROLLER_BUTTON_A));
                    CHECK_EQ(probe.controller_button_a_press, 1);
                    CHECK_EQ(probe.controller_axis_right_press, 1);
                    CHECK(!fis_zero(input->iGetAsyncControllerState().axis.right.magnitude));

                    // Disconnect mid-hold: SDL queues GAMEPAD_REMOVED without GAMEPAD_BUTTON_UP.
                    CHECK(SDL_DetachVirtualJoystick(vid));
                    vjoy_guard.detached = true;
                    SDL_PumpEvents();
                    input->ControllerUpdate();

                    CHECK(!input->iGetAsyncKeyState(XR_CONTROLLER_BUTTON_A));
                    CHECK(fis_zero(input->iGetAsyncControllerState().axis.right.magnitude));
                    CHECK_EQ(probe.controller_button_a_release, 1);
                    CHECK_EQ(probe.controller_axis_right_release, 1);
                    if (!input->IsControllerAvailable())
                        CHECK(input->IsCurrentInputTypeKeyboardMouse());
                }
            }
        }
    }
}

void test_sdl_event_storm_drain_and_input_budget()
{
    xr_test::TempDir root("engine_sdl_event_storm");
    CHECK(root.ok());
    if (!root.ok())
        return;

    const std::string fsltx = (root.path() / "fsgame.ltx").string();
    build_scratch_game_tree(root.path());

    const std::string cmd = "-platform null -nogame -nosound -max_frames 1 -fsltx " + fsltx;
    const auto backend = CApplication::SelectPlatform(cmd.c_str());
    CHECK(backend.has_value());
    if (!backend)
        return;

    RendererModule* const null_module = xray::render::GetNullRendererModule();
    CHECK(null_module != nullptr);
    if (!null_module)
        return;

    const bool wasEventsInit = SDL_WasInit(SDL_INIT_EVENTS) != 0;
    const bool wasGamepadInit = SDL_WasInit(SDL_INIT_GAMEPAD) != 0;
    CHECK(SDL_InitSubSystem(SDL_INIT_EVENTS | SDL_INIT_GAMEPAD));

    struct SdlSubsystemGuard
    {
        bool quit_gamepad;
        bool quit_events;
        ~SdlSubsystemGuard()
        {
            SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
            if (quit_gamepad)
                SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
            if (quit_events)
                SDL_QuitSubSystem(SDL_INIT_EVENTS);
        }
    } sdl_guard{!wasGamepadInit, !wasEventsInit};

    const std::array<RendererModule*, 1> modules = {null_module};
    {
        CApplication app(cmd.c_str(), *backend, nullptr, std::span<RendererModule* const>{modules});
        CRenderDevice& device = xray::engine::GetDevice();
        CInput* const input = xray::engine::GetInput();
        CHECK(input != nullptr);
        if (!input)
            return;

        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);

        // 1. Bounded batch window/display drain must clear > 32 queued WINDOW_* and DISPLAY_* events in 1 frame.
        for (int i = 0; i < 120; ++i)
        {
            SDL_Event wev{};
            wev.type = (i % 2 == 0) ? SDL_EVENT_WINDOW_FOCUS_LOST : SDL_EVENT_WINDOW_FOCUS_GAINED;
            CHECK(SDL_PushEvent(&wev));

            if (i % 4 == 0)
            {
                SDL_Event dev{};
                dev.type = SDL_EVENT_DISPLAY_ORIENTATION;
                CHECK(SDL_PushEvent(&dev));
            }
        }
        DrainWindowAndDisplayEvents(device);
        CHECK_EQ(SDL_PeepEvents(nullptr, 0, SDL_PEEKEVENT, SDL_EVENT_DISPLAY_FIRST, SDL_EVENT_DISPLAY_LAST), 0);
        CHECK_EQ(SDL_PeepEvents(nullptr, 0, SDL_PEEKEVENT, SDL_EVENT_WINDOW_FIRST, SDL_EVENT_WINDOW_LAST), 0);

        // 2. Active 500 Hz SdlEventStorm: bounded residual depth, < 2 ms/frame input processing,
        //    and zero leaked events after Quiesce() + one drain frame.
        xray::engine::SdlEventStorm storm;
        xray::engine::SdlEventStormConfig cfg{};
        cfg.rate_hz = 500;
        cfg.enable_virtual_hotplug = true;
        cfg.enable_window_focus_events = true;
        CHECK(storm.Start(cfg));

        double total_input_ms = 0.0;
        constexpr int kFrames = 6;
        for (int f = 0; f < kFrames; ++f)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(12));

            DrainWindowAndDisplayEvents(device);

            const auto t0 = std::chrono::steady_clock::now();
            input->ControllerUpdate();
            input->KeyUpdate();
            input->MouseUpdate();
            const auto t1 = std::chrono::steady_clock::now();
            total_input_ms += std::chrono::duration<double, std::milli>(t1 - t0).count();

            DrainUnhandledSdlEvents(false);

            const int residual = SDL_PeepEvents(nullptr, 0, SDL_PEEKEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST);
            CHECK(residual >= 0 && residual <= 64);
        }

        storm.Quiesce();
        CHECK(storm.IsQuiesced());

        DrainWindowAndDisplayEvents(device);
        {
            const auto t0 = std::chrono::steady_clock::now();
            input->ControllerUpdate();
            input->KeyUpdate();
            input->MouseUpdate();
            const auto t1 = std::chrono::steady_clock::now();
            total_input_ms += std::chrono::duration<double, std::milli>(t1 - t0).count();
        }
        DrainUnhandledSdlEvents(false);

        CHECK_EQ(SDL_PeepEvents(nullptr, 0, SDL_PEEKEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST), 0);

        const double avg_input_ms = total_input_ms / static_cast<double>(kFrames + 1);
        CHECK(avg_input_ms < 2.0);

        const auto st = storm.GetStats();
        CHECK(st.running);
        CHECK(st.ticks_produced >= 10u);
        CHECK(st.events_pushed >= 50u);
        CHECK_EQ(st.push_failures, u64{0});
        CHECK(st.virtual_hotplug_cycles >= 1u);
        CHECK(st.user_event_type >= SDL_EVENT_USER);

        storm.Stop();
        CHECK(!storm.IsRunning());
    }
}

void test_sdl_event_storm_application_run_and_immediate_quit()
{
    const char* selected_driver = nullptr;
    bool has_offscreen_driver = false;
    const int num_drivers = SDL_GetNumVideoDrivers();
    for (int i = 0; i < num_drivers; ++i)
    {
        const char* drv = SDL_GetVideoDriver(i);
        if (!drv)
            continue;
        if (std::string(drv) == "dummy")
        {
            selected_driver = "dummy";
            break;
        }
        if (std::string(drv) == "offscreen")
            has_offscreen_driver = true;
    }
    if (!selected_driver && has_offscreen_driver)
        selected_driver = "offscreen";
    if (!selected_driver)
        return;

    struct VideoDriverHintGuard
    {
        std::string prev_value;
        bool had_prev{false};
        explicit VideoDriverHintGuard(const char* driver)
        {
            if (const char* old = SDL_GetHint(SDL_HINT_VIDEO_DRIVER))
            {
                had_prev = true;
                prev_value = old;
            }
            SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, driver, SDL_HINT_OVERRIDE);
        }
        ~VideoDriverHintGuard()
        {
            if (had_prev)
                SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, prev_value.c_str(), SDL_HINT_OVERRIDE);
            else
                SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
        }
    } hint_guard(selected_driver);

    xr_test::TempDir root("engine_sdl_storm_run");
    CHECK(root.ok());
    if (!root.ok())
        return;

    const std::string fsltx = (root.path() / "fsgame.ltx").string();
    build_scratch_game_tree(root.path());

    const std::string cmd = "-nogame -nosound -nosplash -qa_event_storm -fsltx " + fsltx;
    const auto backend = CApplication::SelectPlatform(cmd.c_str());
    CHECK(backend.has_value());
    if (!backend)
        return;
    CHECK(*backend != xray::platform::Backend::Null);

    RendererModule* const null_module = xray::render::GetNullRendererModule();
    CHECK(null_module != nullptr);
    if (!null_module)
        return;

    const std::array<RendererModule*, 1> modules = {null_module};
    {
        CApplication app(cmd.c_str(), *backend, nullptr, std::span<RendererModule* const>{modules});
        CRenderDevice& device = xray::engine::GetDevice();
        const auto* const render_backend = null_module->GetRenderBackend();
        CHECK(render_backend != nullptr);
        if (!render_backend)
            return;

        // Verify DrainWindowAndDisplayEvents preserves the LAST activation state across > 32 queued WINDOW_* events.
        CHECK(device.m_sdlWnd != nullptr);
        if (device.m_sdlWnd)
        {
            const Uint32 wid = SDL_GetWindowID(device.m_sdlWnd);
            const Flags32 saved_flags = psDeviceFlags;
            psDeviceFlags.set(rsAlwaysActive, FALSE);

            for (int i = 0; i < 60; ++i)
            {
                SDL_Event ev{};
                ev.type = (i == 59) ? SDL_EVENT_WINDOW_FOCUS_LOST : SDL_EVENT_WINDOW_FOCUS_GAINED;
                ev.window.windowID = wid;
                CHECK(SDL_PushEvent(&ev));
            }
            DrainWindowAndDisplayEvents(device);
            CHECK(!device.b_is_InFocus);
            CHECK(!device.b_is_Active);
            CHECK_EQ(SDL_PeepEvents(nullptr, 0, SDL_PEEKEVENT, SDL_EVENT_WINDOW_FIRST, SDL_EVENT_WINDOW_LAST), 0);

            for (int i = 0; i < 60; ++i)
            {
                SDL_Event ev{};
                ev.type = (i == 59) ? SDL_EVENT_WINDOW_FOCUS_GAINED : SDL_EVENT_WINDOW_FOCUS_LOST;
                ev.window.windowID = wid;
                CHECK(SDL_PushEvent(&ev));
            }
            DrainWindowAndDisplayEvents(device);
            CHECK(device.b_is_InFocus);
            CHECK(device.b_is_Active);
            CHECK_EQ(SDL_PeepEvents(nullptr, 0, SDL_PEEKEVENT, SDL_EVENT_WINDOW_FIRST, SDL_EVENT_WINDOW_LAST), 0);

            psDeviceFlags = saved_flags;
            if (TaskScheduler)
                TaskScheduler->Pause(false);
        }

        struct StormQuitProbe final : public pureFrame
        {
            const xray::render::IRenderBackend* backend{};
            u32 frames_seen{0};
            bool quit_pushed{false};
            std::uint64_t ticks_at_quit{0};

            void OnFrame() override
            {
                ++frames_seen;
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                if (!quit_pushed && frames_seen >= 8 &&
                    xray::engine::SdlEventStorm::Shared().GetStats().ticks_produced >= 12u)
                {
                    quit_pushed = true;
                    ticks_at_quit = xray::render::GetNullBackendStats(*backend).ticks;
                    SDL_Event quit{};
                    quit.type = SDL_EVENT_QUIT;
                    CHECK(SDL_PushEvent(&quit));
                }
            }
        } probe;
        probe.backend = render_backend;

        device.seqFrame.Add(&probe);
        CHECK_EQ(app.Run(), 0);
        device.seqFrame.Remove(&probe);

        CHECK(probe.quit_pushed);
        CHECK(xray::render::GetNullBackendStats(*render_backend).ticks <= probe.ticks_at_quit + 1u);
        CHECK(!xray::engine::SdlEventStorm::Shared().IsRunning());

        const auto ip = xray::engine::GetInputProcessStats();
        CHECK(ip.frames >= 8u);
        CHECK(ip.avg_ms < 2.0);
    }

    CHECK(xray::engine::TryRuntime() == nullptr);
}
} // namespace

int main()
{
    test_select_platform_requires_nogame_for_null();
    test_select_platform_null_with_nogame();
    test_select_platform_null_with_qa_headless();
    test_application_headless_boot_and_shutdown();
    test_os_quit_disconnects_active_level();
    test_rain_pick_and_renew_sequences_height_before_renew();
    test_phase1_read_job_queue_and_removal();
    test_string_table_deterministic_overlay_order();
    test_quit_label_platform_resolution();
    test_stats_filtered_log_and_qpc_concurrency();
    test_window_deactivate_respects_always_active_task_pause();
    test_frame_phase_seq_parallel_and_reentrant_event_api();
    test_seq_parallel_and_phase1_concurrency();
    test_frame_pacer_and_slack_policies();
    test_controller_stick_vertical_sensitivity_parity();
    test_sdl_event_queue_drain_and_input_transition_guard();
    test_sdl_event_storm_drain_and_input_budget();
    test_sdl_event_storm_application_run_and_immediate_quit();
    return xr_test::finish("engine_smoke_test");
}
