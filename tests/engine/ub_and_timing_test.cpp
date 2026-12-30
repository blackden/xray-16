// L3 `engine` (Wave B / M6 B2-L3): deterministic 1-to-1 regression tests for
// dormant UB, strict-weak-ordering comparators, timing/fmod/dt guards, and
// member initialization / shutdown safety.

#include "common/temp_dir.hpp"
#include "common/xr_test.hpp"

#include "core/xrCore.h"
#include "core/Animation/Motion.hpp"
#include "render/RenderBackendNull.hpp"
#include "vfs/vfs.h"

#include "xrEngine/CameraManager.h"
#include "xrEngine/Engine.h"
#include "xrEngine/EngineRuntime.hpp"
#include "xrEngine/Environment.h"
#include "xrEngine/EventAPI.h"
#include "xrEngine/LightAnimLibrary.h"
#include "xrEngine/ObjectAnimator.h"
#include "xrEngine/Stats.h"
#include "xrEngine/XR_IOConsole.h"
#include "xrEngine/device.h"
#include "xrEngine/x_ray.h"
#include "xrEngine/xr_collide_form.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <limits>
#include <span>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace
{
void build_scratch_game_tree(const fs::path& root)
{
    fs::create_directories(root / "gamedata" / "configs");
    fs::create_directories(root / "gamedata" / "anims");
    fs::create_directories(root / "gamedata" / "shaders");
    fs::create_directories(root / "_appdata_" / "logs");
    fs::create_directories(root / "_appdata_" / "savedgames");
    fs::create_directories(root / "_appdata_" / "screenshots");

    xr_test::WriteFile(root / "fsgame.ltx", "$app_data_root$ = true| false| $fs_root$| _appdata_\\\r\n"
                                            "$arch_dir$ = false| false| $fs_root$\r\n"
                                            "$game_data$ = false| true| $fs_root$| gamedata\\\r\n"
                                            "$game_config$ = true| false| $game_data$| configs\\\r\n"
                                            "$game_anims$ = true| false| $game_data$| anims\\\r\n"
                                            "$level$ = false| false| $game_data$| levels\\\r\n"
                                            "$game_shaders$ = true| true| $game_data$| shaders\\\r\n"
                                            "$logs$ = true| false| $app_data_root$| logs\\\r\n"
                                            "$screenshots$ = true| false| $app_data_root$| screenshots\\\r\n"
                                            "$game_saves$ = true| false| $app_data_root$| savedgames\\\r\n"
                                            "$downloads$ = false| false| $app_data_root$\r\n");

    xr_test::WriteFile(root / "gamedata" / "configs" / "system.ltx", "[sound]\r\n"
                                                                     "occlusion_scale = 0.5\r\n");
    xr_test::WriteFile(root / "gamedata" / "configs" / "game.ltx", "[game_type]\r\n");
}

struct TestEventReceiver final : public IEventReceiver
{
    int calls{0};
    void OnEvent(EVENT, u64, u64) override { ++calls; }
};

void test_float_less_nan_safe_strict_weak_order()
{
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const float ninf = -std::numeric_limits<float>::infinity();

    // Irreflexivity and total order with NaN
    CHECK(!CEnvironment::float_less_nan_safe(nan, nan));
    CHECK(!CEnvironment::float_less_nan_safe(1.0f, 1.0f));
    CHECK(CEnvironment::float_less_nan_safe(nan, ninf));
    CHECK(CEnvironment::float_less_nan_safe(nan, 0.0f));
    CHECK(!CEnvironment::float_less_nan_safe(0.0f, nan));
    CHECK(CEnvironment::float_less_nan_safe(ninf, inf));

    std::vector<float> values{10.0f, nan, 0.0f, inf, -5.0f, nan, ninf, 3.0f};
    std::sort(values.begin(), values.end(), CEnvironment::float_less_nan_safe);
    CHECK(std::is_sorted(values.begin(), values.end(), CEnvironment::float_less_nan_safe));
    CHECK(std::isnan(values[0]));
    CHECK(std::isnan(values[1]));
    CHECK_EQ(values[2], ninf);
    CHECK_EQ(values.back(), inf);
}

void test_light_anim_fmod_and_bounds()
{
    // Non-zero first key (key 2) exercises B == Keys.begin() in InterpolateRGB & PrevKeyFrame.
    CLAItem item;
    item.fFPS = 10.0f;
    item.iFrameCount = 10; // period = 1.0s
    item.InsertKey(2, color_rgba(10, 20, 30, 255));
    item.InsertKey(8, color_rgba(110, 120, 130, 255));

    int frame = -1;

    // Exact period boundary (T == 1.0f -> frame 0, never OOB iFrameCount)
    const u32 c_period = item.CalculateRGB(1.0f, frame);
    CHECK_EQ(frame, 0);
    CHECK_EQ(c_period, color_rgba(10, 20, 30, 255));

    // Near-boundary float (just shy of 1.0s) must clamp to [0, iFrameCount - 1]
    item.CalculateRGB(0.9999999f, frame);
    CHECK(frame >= 0 && frame < item.iFrameCount);

    // Large T (simulating long-session fTimeGlobal) stays within [0, iFrameCount - 1]
    item.CalculateRGB(1.0e6f, frame);
    CHECK(frame >= 0 && frame < item.iFrameCount);

    // Negative T wraps cleanly into [0, iFrameCount - 1] instead of negative frame UB
    const u32 c_neg = item.CalculateRGB(-0.25f, frame);
    CHECK(frame >= 0 && frame < item.iFrameCount);
    CHECK_EQ(frame, 7);
    CHECK(c_neg != 0u);

    // CalculateBGR with negative T and NaN
    const u32 c_bgr = item.CalculateBGR(-0.25f, frame);
    CHECK_EQ(frame, 7);
    CHECK(c_bgr != 0u);

    // NaN / Inf / zero fFPS / zero iFrameCount must not crash or produce OOB frame
    item.CalculateRGB(std::numeric_limits<float>::quiet_NaN(), frame);
    CHECK_EQ(frame, 0);
    item.CalculateRGB(std::numeric_limits<float>::infinity(), frame);
    CHECK_EQ(frame, 0);

    // Non-finite fFPS (NaN / +inf) must not produce NaN period/phase or float-cast-overflow in CalculateRGB/BGR
    {
        CLAItem bad_fps = item;
        bad_fps.fFPS = std::numeric_limits<float>::quiet_NaN();
        frame = -1;
        CHECK_EQ(bad_fps.CalculateRGB(1.0f, frame), color_rgba(10, 20, 30, 255));
        CHECK_EQ(frame, 0);
        frame = -1;
        CHECK_EQ(bad_fps.CalculateBGR(1.0f, frame), color_rgba(30, 20, 10, 255));
        CHECK_EQ(frame, 0);

        bad_fps.fFPS = std::numeric_limits<float>::infinity();
        frame = -1;
        CHECK_EQ(bad_fps.CalculateRGB(1.0f, frame), color_rgba(10, 20, 30, 255));
        CHECK_EQ(frame, 0);
        frame = -1;
        CHECK_EQ(bad_fps.CalculateBGR(1.0f, frame), color_rgba(30, 20, 10, 255));
        CHECK_EQ(frame, 0);
    }

    // Keyframe navigation at boundaries (no Keys.begin() decrement or Keys.rend() deref)
    CHECK_EQ(item.FirstKeyFrame(), 2);
    CHECK_EQ(item.LastKeyFrame(), 8);
    CHECK_EQ(item.PrevKeyFrame(0), 2);
    CHECK_EQ(item.PrevKeyFrame(2), 2);
    CHECK_EQ(item.PrevKeyFrame(5), 2);
    CHECK_EQ(item.PrevKeyFrame(100), 8);
    CHECK_EQ(item.NextKeyFrame(0), 2);
    CHECK_EQ(item.NextKeyFrame(8), 8);
    CHECK_EQ(item.NextKeyFrame(100), 8);

    // Zero FPS / zero frame count guard
    CLAItem degenerate;
    degenerate.fFPS = 0.0f;
    degenerate.iFrameCount = 0;
    CHECK_EQ(degenerate.CalculateRGB(1.0f, frame), u32{0});
    CHECK_EQ(frame, 0);
    CHECK_EQ(degenerate.FirstKeyFrame(), 0);
    CHECK_EQ(degenerate.LastKeyFrame(), 0);
    CHECK_EQ(degenerate.PrevKeyFrame(0), 0);
    CHECK_EQ(degenerate.NextKeyFrame(0), 0);
}

void test_skeleton_selement_sorted_disabled()
{
    xr_vector<CCF_Skeleton::SElement> elements;
    elements.emplace_back(0, 1);
    elements.emplace_back(2, 1);
    elements.emplace_back(5, 1);
    elements.emplace_back(9, 1);

    // Disabling bone 2 via disabled flag preserves strictly ascending elem_id order for lower_bound.
    elements[1].disabled = true;
    CHECK(!elements[1].valid());
    CHECK(elements[2].valid());

    auto find_elem = [&elements](u16 id) -> bool
    {
        const auto it =
            std::lower_bound(elements.begin(), elements.end(), id,
                             [](const CCF_Skeleton::SElement& e, u16 target) { return e.elem_id < target; });
        return it != elements.end() && it->elem_id == id && it->valid();
    };

    CHECK(find_elem(0));
    CHECK(!find_elem(2));
    CHECK(find_elem(5));
    CHECK(find_elem(9));
    // Querying beyond max element must return false without dereferencing elements.end().
    CHECK(!find_elem(99));
}

void test_headless_engine_subsystems()
{
    xr_test::TempDir root("engine_ub_timing");
    CHECK(root.ok());
    if (!root.ok())
        return;

    const std::string fsltx = (root.path() / "fsgame.ltx").string();
    build_scratch_game_tree(root.path());

    const std::string cmd = "-platform null -nogame -nosound -max_frames 2 -fsltx " + fsltx;
    const auto backend = CApplication::SelectPlatform(cmd.c_str());
    CHECK(backend.has_value());
    RendererModule* const null_module = xray::render::GetNullRendererModule();
    CHECK(null_module != nullptr);
    if (!backend || !null_module)
        return;

    const std::array<RendererModule*, 1> modules = {null_module};
    CApplication app(cmd.c_str(), *backend, nullptr, std::span<RendererModule* const>{modules});

    // 1. CEnvironment sort_env_pred / sort_env_etl_pred with NaN exec_time
    {
        CEnvDescriptor d0("00:00:00");
        CEnvDescriptor d1("06:00:00");
        CEnvDescriptor d2("12:00:00");
        d0.exec_time = 43200.0f;
        d1.exec_time = std::numeric_limits<float>::quiet_NaN();
        d2.exec_time = 0.0f;
        d0.exec_time_loaded = 43200.0f;
        d1.exec_time_loaded = std::numeric_limits<float>::quiet_NaN();
        d2.exec_time_loaded = 0.0f;

        CEnvironment::EnvVec vec;
        vec.push_back(&d0);
        vec.push_back(&d1);
        vec.push_back(&d2);
        std::sort(vec.begin(), vec.end(), CEnvironment::sort_env_pred);
        CHECK(std::is_sorted(vec.begin(), vec.end(), CEnvironment::sort_env_pred));
        std::sort(vec.begin(), vec.end(), CEnvironment::sort_env_etl_pred);
        CHECK(std::is_sorted(vec.begin(), vec.end(), CEnvironment::sort_env_etl_pred));
    }

    // 2. CEventAPI::Dump() string comparator + Handler_Detach nulling when dwRefCount > 0
    {
        CEventAPI& api = xray::engine::GetEngine().Event;
        TestEventReceiver r1;
        TestEventReceiver r2;
        EVENT ev_z = api.Handler_Attach("TEST_UB:Z_EVENT", &r1);
        EVENT ev_a = api.Handler_Attach("TEST_UB:A_EVENT", &r2);
        EVENT ev_a_extra = api.Create("TEST_UB:A_EVENT");
        CHECK(ev_z != nullptr);
        CHECK(ev_a != nullptr);
        CHECK_EQ(ev_a, ev_a_extra);

        api.Dump();

        api.Handler_Detach(ev_a, &r2);
        CHECK(ev_a == nullptr);
        // Second detach with nulled handle must be a safe no-op
        api.Handler_Detach(ev_a, &r2);

        api.Destroy(ev_a_extra);
        api.Handler_Detach(ev_z, &r1);
        CHECK(ev_z == nullptr);
    }

    // 3. CConsole uninitialized-Init destruction & double-Destroy safety
    {
        {
            CConsole uninit_console;
            (void)uninit_console;
        }
        {
            CConsole double_destroy_console;
            double_destroy_console.Initialize();
            double_destroy_console.Destroy();
            double_destroy_console.Destroy();
        }
    }

    // 4. CObjectAnimator deterministic xr_strcmp sort & lower_bound lookup
    {
        {
            IWriter* w = FS.w_open("$game_anims$", "test_ub_motions.anms");
            CHECK(w != nullptr);
            if (w)
            {
                w->w_u32(3);
                for (const char* name : {"zeta_anim", "alpha_anim", "middle_anim"})
                {
                    COMotion m;
                    m.SetName(name);
                    m.SetParam(0, 10, 30.0f);
                    m.Save(*w);
                }
                FS.w_close(w);
            }
        }

        CObjectAnimator anim;
        anim.Load("test_ub_motions.anms");
        COMotion* m_alpha = anim.Play(false, "alpha_anim");
        CHECK(m_alpha != nullptr);
        if (m_alpha)
            CHECK_STR(m_alpha->Name(), "alpha_anim");

        COMotion* m_mid = anim.Play(true, "middle_anim");
        CHECK(m_mid != nullptr);
        if (m_mid)
            CHECK_STR(m_mid->Name(), "middle_anim");

        COMotion* m_zeta = anim.Play(false, "zeta_anim");
        CHECK(m_zeta != nullptr);
        if (m_zeta)
            CHECK_STR(m_zeta->Name(), "zeta_anim");
    }

    // 5. CCameraManager::Update zero-width aspect guard when paused (fTimeDelta == 0)
    {
        CRenderDevice& dev = xray::engine::GetDevice();
        const u32 prev_frame = dev.dwFrame;
        const float prev_w2 = dev.fWidth_2;
        const float prev_h2 = dev.fHeight_2;
        const float prev_dt = dev.fTimeDelta;

        dev.dwFrame = 1;
        dev.fWidth_2 = 0.0f;
        dev.fHeight_2 = 0.0f;
        dev.fTimeDelta = 0.0f;

        CCameraManager cam(false);
        cam.Update({0.f, 0.f, 0.f}, {0.f, 0.f, 1.f}, {0.f, 1.f, 0.f}, 67.5f, 1.0f, 100.0f, 0);
        CHECK(std::isfinite(cam.Aspect()));
        CHECK(std::isfinite(cam.Fov()));

        dev.dwFrame = prev_frame;
        dev.fWidth_2 = prev_w2;
        dev.fHeight_2 = prev_h2;
        dev.fTimeDelta = prev_dt;
    }

    // 6. CStats construct/destruct without OnDeviceCreate
    {
        CStats stats;
        (void)stats;
    }
}
} // namespace

int main()
{
    test_float_less_nan_safe_strict_weak_order();
    test_light_anim_fmod_and_bounds();
    test_skeleton_selement_sorted_disabled();
    test_headless_engine_subsystems();
    return xr_test::finish("engine_ub_and_timing_test");
}
