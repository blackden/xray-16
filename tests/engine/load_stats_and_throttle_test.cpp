// L3 `engine` (M3 #173): deterministic regression tests for [LOAD_STATS] formatting,
// LoadDrawThrottle policy, ScopedLoadPhaseTimer delta exclusion, and IGame_Persistent
// load-session lifecycle / Device.Reset(true) resize guards.

#include "common/temp_dir.hpp"
#include "common/xr_test.hpp"

#include "core/xrCore.h"
#include "core/log.h"
#include "render/RenderBackendNull.hpp"

#include "xrEngine/Engine.h"
#include "xrEngine/EngineRuntime.hpp"
#include "xrEngine/IGame_Persistent.h"
#include "xrEngine/ILoadingScreen.h"
#include "xrEngine/LoadStats.hpp"
#include "xrEngine/device.h"
#include "xrEngine/x_ray.h"

#include <array>
#include <chrono>
#include <filesystem>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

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

    xr_test::WriteFile(root / "gamedata" / "configs" / "system.ltx", "[sound]\r\n"
                                                                     "occlusion_scale = 0.5\r\n");
    xr_test::WriteFile(root / "gamedata" / "configs" / "game.ltx", "[game_type]\r\n");
}

class MockLoadingScreen final : public ILoadingScreen
{
public:
    void Initialize() override {}
    bool IsShown() const override { return shown; }
    void Show(bool s) override { shown = s; }

    void Update(int stagesCompleted, int stagesTotal) override
    {
        ++update_calls;
        last_completed = stagesCompleted;
        last_total = stagesTotal;
    }

    void Draw() override { ++draw_calls; }

    void SetLevelLogo(const char*) override {}
    void SetStageTitle(const char*) override {}
    void SetStageTip(const char*, const char*, const char*) override {}

    bool shown{false};
    int update_calls{0};
    int last_completed{0};
    int last_total{0};
    int draw_calls{0};
};

struct LogCapture
{
    std::vector<std::string> lines;
    LogCallback prev_cb{};

    static void OnLog(void* ctx, const char* s)
    {
        auto* self = static_cast<LogCapture*>(ctx);
        if (s)
            self->lines.emplace_back(s);
        if (self->prev_cb)
            self->prev_cb(s);
    }

    void Install() { prev_cb = SetLogCB(LogCallback(&LogCapture::OnLog, this)); }
    void Uninstall() { SetLogCB(prev_cb); }

    std::vector<std::string> LoadStatsLines() const
    {
        std::vector<std::string> out;
        for (const auto& l : lines)
        {
            if (l.find("[LOAD_STATS]") != std::string::npos)
                out.push_back(l);
        }
        return out;
    }
};

void test_load_stats_formatting_and_null()
{
    using xray::engine::FormatLoadStatsLine;
    using xray::engine::LoadStatsSnapshot;

    // Case 1: all-zero renderer_null snapshot
    {
        const LoadStatsSnapshot zero{};
        const xr_string line = FormatLoadStatsLine(zero);
        const std::string s(line.c_str());

        CHECK(s.rfind("* [LOAD_STATS] ", 0) == 0);
        CHECK(s.find("vfs=0.0ms") != std::string::npos);
        CHECK(s.find("xsgc_read=0.0ms") != std::string::npos);
        CHECK(s.find("xsgc_compile=0.0ms(hits=0,misses=0)") != std::string::npos);
        CHECK(s.find("cdb=0.0ms") != std::string::npos);
        CHECK(s.find("spawn=0.0ms") != std::string::npos);
        CHECK(s.find("lua=0.0ms") != std::string::npos);
        CHECK(s.find("obj_prefetch=0.0ms") != std::string::npos);
        CHECK(s.find("models_prefetch=0.0ms") != std::string::npos);
        CHECK(s.find("upload_cpu=0.0ms") != std::string::npos);
        CHECK(s.find("upload_gpu=0.0ms(textures=0)") != std::string::npos);
        CHECK(s.find("load_draw=0.0ms(draws=0,skipped=0)") != std::string::npos);
        CHECK(s.find("total=0.0ms") != std::string::npos);
        CHECK(s.find("ERROR") == std::string::npos);
        CHECK(s.find("FATAL") == std::string::npos);
    }

    // Case 2: realistic populated values matching exact SPEC format
    {
        LoadStatsSnapshot snap{};
        snap.vfs_ms = 162.7;
        snap.xsgc_read_ms = 12.3;
        snap.xsgc_compile_ms = 45.6;
        snap.xsgc_hits = 280;
        snap.xsgc_misses = 10;
        snap.cdb_ms = 345.0;
        snap.spawn_ms = 812.4;
        snap.lua_ms = 190.2;
        snap.obj_prefetch_ms = 8.5;
        snap.models_prefetch_ms = 41.2;
        snap.upload_cpu_ms = 320.5;
        snap.upload_gpu_ms = 185.3;
        snap.textures_uploaded = 742;
        snap.load_draw_ms = 110.4;
        snap.load_draw_calls = 18;
        snap.load_draw_skipped = 42;
        snap.total_ms = 2950.1;

        const xr_string line = FormatLoadStatsLine(snap);
        CHECK_STR(line.c_str(),
                  "* [LOAD_STATS] vfs=162.7ms xsgc_read=12.3ms xsgc_compile=45.6ms(hits=280,misses=10) "
                  "cdb=345.0ms spawn=812.4ms lua=190.2ms obj_prefetch=8.5ms models_prefetch=41.2ms "
                  "upload_cpu=320.5ms upload_gpu=185.3ms(textures=742) load_draw=110.4ms(draws=18,skipped=42) "
                  "total=2950.1ms");
        CHECK(std::string(line.c_str()).find("ERROR") == std::string::npos);
        CHECK(std::string(line.c_str()).find("FATAL") == std::string::npos);
    }
}

void test_load_draw_throttle_policy()
{
    using namespace std::chrono_literals;
    using xray::engine::LoadDrawThrottle;

    LoadDrawThrottle throttle;
    const auto base = std::chrono::steady_clock::time_point(1000ms);

    CHECK(!throttle.HasDrawnInitial());
    CHECK(!throttle.HasDrawnFinal());

    // Initial frame is guaranteed at t=0ms, 0%
    CHECK(throttle.ShouldDraw(base + 0ms, 0));
    CHECK(throttle.HasDrawnInitial());
    CHECK(!throttle.HasDrawnFinal());

    // Throttled inside 33ms window
    CHECK(!throttle.ShouldDraw(base + 1ms, 10));
    CHECK(!throttle.ShouldDraw(base + 15ms, 35));
    CHECK(!throttle.ShouldDraw(base + 32ms, 80));

    // >= 33ms elapsed -> allowed
    CHECK(throttle.ShouldDraw(base + 33ms, 85));
    CHECK(!throttle.HasDrawnFinal());

    // Final 100% frame is guaranteed even though only 1ms elapsed
    CHECK(throttle.ShouldDraw(base + 34ms, 100));
    CHECK(throttle.HasDrawnFinal());

    // Final 100% frame is not duplicated inside interval
    CHECK(!throttle.ShouldDraw(base + 35ms, 100));

    // force=true draws within interval
    CHECK(throttle.ShouldDraw(base + 35ms, 100, true));

    // Clean Reset() across save/load cycles
    throttle.Reset();
    CHECK(!throttle.HasDrawnInitial());
    CHECK(!throttle.HasDrawnFinal());
    CHECK(throttle.ShouldDraw(base + 36ms, 0));
    CHECK(throttle.HasDrawnInitial());
    CHECK(!throttle.HasDrawnFinal());

    // Initial call already at 100% marks both initial and final
    throttle.Reset();
    CHECK(throttle.ShouldDraw(base + 40ms, 100));
    CHECK(throttle.HasDrawnInitial());
    CHECK(throttle.HasDrawnFinal());

    // Boundary inputs: epoch time_point{}, negative progress_pct (-10), force at < 100%, and > 100 (150)
    throttle.Reset();
    CHECK(throttle.ShouldDraw(std::chrono::steady_clock::time_point{}, -10));
    CHECK(throttle.HasDrawnInitial());
    CHECK(!throttle.HasDrawnFinal());

    CHECK(throttle.ShouldDraw(std::chrono::steady_clock::time_point{} + 5ms, 50, true));
    CHECK(!throttle.HasDrawnFinal());

    CHECK(throttle.ShouldDraw(std::chrono::steady_clock::time_point{} + 10ms, 150));
    CHECK(throttle.HasDrawnFinal());
}

void test_persistent_load_session_and_guards()
{
    xr_test::TempDir root("engine_load_stats_session");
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
    CApplication app(cmd.c_str(), *backend, nullptr, std::span<RendererModule* const>{modules});

    MockLoadingScreen mock_screen;
    IGame_Persistent persistent;
    persistent.m_pLoadingScreen = &mock_screen;
    g_pGamePersistent = &persistent;

    struct PersistentGuard
    {
        IGame_Persistent* p;
        ~PersistentGuard()
        {
            p->m_pLoadingScreen = nullptr;
            g_pGamePersistent = nullptr;
        }
    } guard{&persistent};

    LogCapture capture;
    capture.Install();
    struct LogGuard
    {
        LogCapture& c;
        ~LogGuard() { c.Uninstall(); }
    } log_guard{capture};

    // 1. Resize / Device.Reset(true) guard: LoadBegin..LoadEnd without BeginGameLoadSession emits nothing.
    {
        capture.lines.clear();
        persistent.LoadBegin();
        CHECK(!persistent.IsLoaded());
        CHECK(!persistent.IsLevelLoadSessionActive());

        persistent.RecordLoadPhase(xray::engine::LoadPhaseKind::Spawn, 42.0);
        CHECK_NEAR(persistent.GetLoadStatsSnapshot().spawn_ms, 0.0, 1e-6);

        persistent.LoadStage(true);
        persistent.EmitLoadStatsIfPending();
        CHECK(capture.LoadStatsLines().empty());

        persistent.LoadEnd();
        CHECK(persistent.IsLoaded());
        CHECK(capture.LoadStatsLines().empty());
    }

    // 2. Non-PreCache session: ScopedLoadPhaseTimer delta exclusion, LoadStage clamping,
    //    throttle counters, and guaranteed final 100% fallback in LoadEnd().
    {
        capture.lines.clear();
        mock_screen = MockLoadingScreen{};

        persistent.LoadBegin();
        persistent.BeginGameLoadSession();
        CHECK(persistent.IsLevelLoadSessionActive());

        persistent.RecordLoadPhase(xray::engine::LoadPhaseKind::Cdb, 12.5);
        persistent.RecordLoadPhase(xray::engine::LoadPhaseKind::ObjectPrefetch, 3.0);
        persistent.RecordLoadPhase(xray::engine::LoadPhaseKind::ModelsPrefetch, 7.5);

        // First LoadStage(true): draws initial frame (0%), increments load_stage to 1.
        persistent.LoadStage(true);
        CHECK_EQ(mock_screen.draw_calls, 1);
        CHECK_EQ(persistent.GetLoadStatsSnapshot().load_draw_calls, u32{1});

        // Second LoadStage(true) immediately: throttled inside 33ms window.
        persistent.LoadStage(true);
        CHECK_EQ(mock_screen.draw_calls, 1);
        CHECK_EQ(persistent.GetLoadStatsSnapshot().load_draw_calls, u32{1});
        CHECK_EQ(persistent.GetLoadStatsSnapshot().load_draw_skipped, u32{1});

        // Nested Spawn timer where lua_delta > wall_ms: must clamp to 0.0 and never go negative.
        {
            xray::engine::ScopedLoadPhaseTimer spawn_timer(&persistent, xray::engine::LoadPhaseKind::Spawn);
            persistent.RecordLoadPhase(xray::engine::LoadPhaseKind::Lua, 500.0);
        }
        CHECK_NEAR(persistent.GetLoadStatsSnapshot().spawn_ms, 0.0, 1e-6);
        CHECK_NEAR(persistent.GetLoadLuaMs(), 500.0, 1e-6);

        // Unnested Spawn timer: measures real positive wall time.
        {
            xray::engine::ScopedLoadPhaseTimer spawn_timer(&persistent, xray::engine::LoadPhaseKind::Spawn);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        CHECK(persistent.GetLoadStatsSnapshot().spawn_ms >= 2.0);

        // LoadEnd() without PreCache: must force final 100% draw before emitting [LOAD_STATS].
        const int draws_before_end = mock_screen.draw_calls;
        persistent.LoadEnd();
        CHECK(persistent.IsLoaded());
        CHECK(!persistent.IsLevelLoadSessionActive());
        CHECK_EQ(mock_screen.last_completed, mock_screen.last_total);
        CHECK(mock_screen.last_total > 0);
        CHECK_EQ(mock_screen.draw_calls, draws_before_end + 1);
        CHECK_EQ(persistent.GetLoadStatsSnapshot().load_draw_calls, u32{2});

        const auto emitted = capture.LoadStatsLines();
        CHECK_EQ(emitted.size(), size_t{1});
        if (!emitted.empty())
        {
            CHECK(emitted[0].find("cdb=12.5ms") != std::string::npos);
            CHECK(emitted[0].find("lua=500.0ms") != std::string::npos);
            CHECK(emitted[0].find("obj_prefetch=3.0ms") != std::string::npos);
            CHECK(emitted[0].find("models_prefetch=7.5ms") != std::string::npos);
            CHECK(emitted[0].find("draws=2,skipped=1") != std::string::npos);
            CHECK(emitted[0].find("ERROR") == std::string::npos);
            CHECK(emitted[0].find("FATAL") == std::string::npos);
        }

        // Duplicate EmitLoadStatsIfPending() is a no-op.
        persistent.EmitLoadStatsIfPending();
        CHECK_EQ(capture.LoadStatsLines().size(), size_t{1});
    }

    // 3. PreCache path + LoadStage clamping + CLoadScreenRenderer::OnRender() + RenderEnd() emit.
    {
        capture.lines.clear();
        mock_screen = MockLoadingScreen{};

        persistent.LoadBegin();
        persistent.BeginGameLoadSession();

        // Advance past max_load_stage (14): verify clamping on Update().
        for (int i = 0; i < 20; ++i)
            persistent.LoadStage(false);
        CHECK_EQ(mock_screen.last_total, 14);
        CHECK_EQ(mock_screen.last_completed, 14);
        CHECK_EQ(persistent.CurrentProgressPct(), 100);
        CHECK_EQ(persistent.CurrentDisplayedProgressPct(), 100);

        CRenderDevice& dev = xray::engine::GetDevice();
        dev.PreCache(2, false);
        CHECK(load_screen_renderer.IsActive());
        CHECK(mock_screen.IsShown());

        // CLoadScreenRenderer::OnRender draws final 100% frame and marks final frame drawn.
        load_screen_renderer.OnRender();
        const int draws_after_precache_render = mock_screen.draw_calls;

        // Two RenderEnd() ticks exhaust dwPrecacheFrame (2 -> 1 -> 0) and emit [LOAD_STATS] once.
        CHECK(dev.RenderBegin());
        dev.RenderEnd();
        CHECK(capture.LoadStatsLines().empty());

        CHECK(dev.RenderBegin());
        dev.RenderEnd();
        CHECK_EQ(capture.LoadStatsLines().size(), size_t{1});

        // Stop() + outer LoadEnd() must neither duplicate [LOAD_STATS] nor duplicate final draw.
        load_screen_renderer.Stop();
        persistent.LoadEnd();
        CHECK(persistent.IsLoaded());
        CHECK_EQ(mock_screen.draw_calls, draws_after_precache_render);
        CHECK_EQ(capture.LoadStatsLines().size(), size_t{1});
    }

    // 4. Off-by-one regression: PreCache(1) when load_stage == max_load_stage - 1 (13/14).
    //    OnFrame() displays 92% and increments load_stage to 14; OnRender() must NOT mark final drawn.
    {
        capture.lines.clear();
        mock_screen = MockLoadingScreen{};

        persistent.LoadBegin();
        persistent.BeginGameLoadSession();
        for (int i = 0; i < 13; ++i)
            persistent.LoadStage(false);
        CHECK_EQ(mock_screen.last_completed, 12);
        CHECK_EQ(mock_screen.last_total, 14);

        CRenderDevice& dev = xray::engine::GetDevice();
        dev.PreCache(1, false);
        CHECK(load_screen_renderer.IsActive());

        // Frame 1: OnFrame updates screen to 13/14 (92%) and increments load_stage to 14.
        load_screen_renderer.OnFrame();
        CHECK_EQ(mock_screen.last_completed, 13);
        CHECK_EQ(mock_screen.last_total, 14);
        CHECK_EQ(persistent.CurrentProgressPct(), 100);
        CHECK_EQ(persistent.CurrentDisplayedProgressPct(), 92);

        // OnRender draws 92% frame; must NOT mark final 100% frame drawn yet.
        load_screen_renderer.OnRender();
        persistent.MarkFinalLoadingFrameDrawn(); // direct guard check while < 100%

        // Exhaust dwPrecacheFrame (1 -> 0) and stop renderer.
        CHECK(dev.RenderBegin());
        dev.RenderEnd();
        CHECK_EQ(capture.LoadStatsLines().size(), size_t{1});

        load_screen_renderer.Stop();
        // Verify HasDrawnFinal() was NOT falsely set by 13/14 OnRender(): if screen stays shown,
        // outer LoadEnd() still updates to (14, 14) and draws the actual 100% frame once.
        mock_screen.shown = true;
        const int draws_before_final_end = mock_screen.draw_calls;
        persistent.LoadEnd();
        CHECK(persistent.IsLoaded());
        CHECK_EQ(mock_screen.last_completed, 14);
        CHECK_EQ(mock_screen.last_total, 14);
        CHECK_EQ(persistent.CurrentDisplayedProgressPct(), 100);
        CHECK_EQ(mock_screen.draw_calls, draws_before_final_end + 1);
        CHECK_EQ(capture.LoadStatsLines().size(), size_t{1});
    }

    // 5. Realistic CRenderDevice::Reset(true) simulation: PreCache(2, false) without BeginGameLoadSession()
    //    must emit zero [LOAD_STATS], followed by a clean second BeginGameLoadSession() cycle.
    {
        capture.lines.clear();
        mock_screen = MockLoadingScreen{};

        CRenderDevice& dev = xray::engine::GetDevice();
        dev.PreCache(2, false);
        CHECK(load_screen_renderer.IsActive());
        CHECK(!persistent.IsLevelLoadSessionActive());

        for (int f = 0; f < 2; ++f)
        {
            load_screen_renderer.OnFrame();
            load_screen_renderer.OnRender();
            CHECK(dev.RenderBegin());
            dev.RenderEnd();
        }
        load_screen_renderer.Stop();
        CHECK(persistent.IsLoaded());
        CHECK(capture.LoadStatsLines().empty());

        // Subsequent real level load session must emit cleanly once.
        mock_screen = MockLoadingScreen{};
        persistent.LoadBegin();
        persistent.BeginGameLoadSession();
        persistent.RecordLoadPhase(xray::engine::LoadPhaseKind::Cdb, 4.2);
        persistent.LoadStage(true);
        persistent.LoadEnd();
        CHECK_EQ(capture.LoadStatsLines().size(), size_t{1});
        if (!capture.LoadStatsLines().empty())
            CHECK(capture.LoadStatsLines()[0].find("cdb=4.2ms") != std::string::npos);
    }
}

void test_precache_preserves_camera_basis_and_loading_screen()
{
    xr_test::TempDir root("engine_precache_camera_basis");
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
    CApplication app(cmd.c_str(), *backend, nullptr, std::span<RendererModule* const>{modules});

    MockLoadingScreen mock_screen;
    IGame_Persistent persistent;
    persistent.m_pLoadingScreen = &mock_screen;
    g_pGamePersistent = &persistent;

    struct PersistentGuard
    {
        IGame_Persistent* p;
        ~PersistentGuard()
        {
            if (load_screen_renderer.IsActive())
                load_screen_renderer.Stop();
            p->m_pLoadingScreen = nullptr;
            g_pGamePersistent = nullptr;
        }
    } guard{&persistent};

    CRenderDevice& dev = xray::engine::GetDevice();

    // Non-North loaded camera basis (facing +X, NOT (0, 0, +1)).
    const Fvector expected_pos{10.0f, 2.0f, -5.0f};
    const Fvector expected_dir{1.0f, 0.0f, 0.0f};
    const Fvector expected_top{0.0f, 1.0f, 0.0f};
    Fvector expected_right{};
    expected_right.crossproduct(expected_top, expected_dir);

    dev.vCameraPosition = expected_pos;
    dev.vCameraDirection = expected_dir;
    dev.vCameraTop = expected_top;
    dev.vCameraRight = expected_right;
    dev.mView.build_camera_dir(expected_pos, expected_dir, expected_top);
    const Fmatrix expected_view = dev.mView;

    dev.PreCache(2, false);
    CHECK_EQ(dev.dwPrecacheFrame, u32{2});
    CHECK(load_screen_renderer.IsActive());
    CHECK(mock_screen.IsShown());

    auto check_camera_basis = [&]()
    {
        CHECK_NEAR(dev.vCameraPosition.x, expected_pos.x, 1e-5f);
        CHECK_NEAR(dev.vCameraPosition.y, expected_pos.y, 1e-5f);
        CHECK_NEAR(dev.vCameraPosition.z, expected_pos.z, 1e-5f);

        CHECK_NEAR(dev.vCameraDirection.x, expected_dir.x, 1e-5f);
        CHECK_NEAR(dev.vCameraDirection.y, expected_dir.y, 1e-5f);
        CHECK_NEAR(dev.vCameraDirection.z, expected_dir.z, 1e-5f);

        CHECK_NEAR(dev.vCameraTop.x, expected_top.x, 1e-5f);
        CHECK_NEAR(dev.vCameraTop.y, expected_top.y, 1e-5f);
        CHECK_NEAR(dev.vCameraTop.z, expected_top.z, 1e-5f);

        CHECK_NEAR(dev.vCameraRight.x, expected_right.x, 1e-5f);
        CHECK_NEAR(dev.vCameraRight.y, expected_right.y, 1e-5f);
        CHECK_NEAR(dev.vCameraRight.z, expected_right.z, 1e-5f);

        for (int r = 0; r < 4; ++r)
        {
            for (int c = 0; c < 4; ++c)
                CHECK_NEAR(dev.mView.m[r][c], expected_view.m[r][c], 1e-5f);
        }
    };

    // Frame 1 (dwPrecacheFrame == 2): OnCameraUpdated() must preserve loaded basis & mView.
    dev.dwFrame = 1;
    dev.OnCameraUpdated();
    check_camera_basis();
    CHECK(load_screen_renderer.IsActive());
    CHECK(mock_screen.IsShown());

    // RenderEnd() decrements dwPrecacheFrame 2 -> 1 and saves camera basis.
    dev.RenderBegin();
    dev.RenderEnd();
    CHECK_EQ(dev.dwPrecacheFrame, u32{1});
    CHECK_NEAR(dev.vCameraDirectionSaved.x, expected_dir.x, 1e-5f);
    CHECK_NEAR(dev.vCameraDirectionSaved.y, expected_dir.y, 1e-5f);
    CHECK_NEAR(dev.vCameraDirectionSaved.z, expected_dir.z, 1e-5f);
    CHECK(load_screen_renderer.IsActive());

    // Frame 2 (dwPrecacheFrame == 1): OnCameraUpdated() still preserves loaded basis.
    dev.dwFrame = 2;
    dev.OnCameraUpdated();
    check_camera_basis();
    CHECK(load_screen_renderer.IsActive());

    dev.RenderBegin();
    dev.RenderEnd();
    CHECK_EQ(dev.dwPrecacheFrame, u32{0});
    load_screen_renderer.Stop();
    CHECK(!load_screen_renderer.IsActive());
}
} // namespace

int main()
{
    test_load_stats_formatting_and_null();
    test_load_draw_throttle_policy();
    test_persistent_load_session_and_guards();
    test_precache_preserves_camera_basis_and_loading_screen();
    return xr_test::finish("load_stats_and_throttle");
}
