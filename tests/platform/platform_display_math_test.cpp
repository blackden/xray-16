// CTest `platform_display_math` (M2.5 #27): pure display / window rules from
// `platform/DisplayMath.hpp` — refresh-rate rounding, closest-mode selection,
// Retina framebuffer scale, main-window filters, focus-loss minimize, mouse grab,
// usable-area window clamp and per-backend window policy (macOS Spaces / Retina).

#include "common/xr_test.hpp"

#include "platform/DisplayMath.hpp"
#include "platform/IWindow.hpp"

#include <cstdint>
#include <limits>
#include <vector>

using namespace xray::platform;

namespace
{
DisplayMode Mode(int w, int h, float hz, float density = 1.0f)
{
    DisplayMode m;
    m.width = w;
    m.height = h;
    m.refresh_rate = hz;
    m.pixel_density = density;
    return m;
}

void test_normalize_refresh_rate()
{
    // Unknown / sub-1 Hz rates (built-in macOS panels report 0) become 60.
    CHECK_EQ(NormalizeRefreshRate(0.0f), 60);
    CHECK_EQ(NormalizeRefreshRate(0.5f), 60);
    CHECK_EQ(NormalizeRefreshRate(-30.0f), 60);
    CHECK_EQ(NormalizeRefreshRate(std::numeric_limits<float>::quiet_NaN()), 60);

    // NTSC-style fractional rates round to the whole Hz used in `vid_mode` tokens.
    CHECK_EQ(NormalizeRefreshRate(59.94f), 60);
    CHECK_EQ(NormalizeRefreshRate(119.88f), 120);
    CHECK_EQ(NormalizeRefreshRate(144.0f), 144);
    CHECK_EQ(NormalizeRefreshRate(1.0f), 1);
}

void test_select_closest_empty()
{
    const std::vector<DisplayMode> none;
    CHECK_EQ(SelectClosestDisplayMode(none, Mode(1920, 1080, 60.0f)), -1);
}

void test_select_closest_exact_match()
{
    const std::vector<DisplayMode> modes = {
        Mode(2560, 1440, 60.0f),
        Mode(1920, 1080, 60.0f),
        Mode(1280, 720, 60.0f),
    };
    CHECK_EQ(SelectClosestDisplayMode(modes, Mode(1920, 1080, 60.0f)), 1);
    CHECK_EQ(SelectClosestDisplayMode(modes, Mode(1280, 720, 60.0f)), 2);
    // No exact size: nearest by |dw| + |dh|.
    CHECK_EQ(SelectClosestDisplayMode(modes, Mode(1366, 768, 60.0f)), 2);
}

void test_select_closest_size_beats_refresh()
{
    // Exact size at the wrong rate wins over a matching rate at the wrong size.
    const std::vector<DisplayMode> modes = {
        Mode(1600, 900, 60.0f),
        Mode(1920, 1080, 144.0f),
    };
    CHECK_EQ(SelectClosestDisplayMode(modes, Mode(1920, 1080, 60.0f)), 1);
}

void test_select_closest_refresh_tie_break()
{
    const std::vector<DisplayMode> modes = {
        Mode(1920, 1080, 120.0f),
        Mode(1920, 1080, 60.0f),
    };
    CHECK_EQ(SelectClosestDisplayMode(modes, Mode(1920, 1080, 60.0f)), 1);
    CHECK_EQ(SelectClosestDisplayMode(modes, Mode(1920, 1080, 120.0f)), 0);
    // Normalized Hz: 59.94 / 119.88 hit the 60 / 120 modes.
    CHECK_EQ(SelectClosestDisplayMode(modes, Mode(1920, 1080, 59.94f)), 1);
    CHECK_EQ(SelectClosestDisplayMode(modes, Mode(1920, 1080, 119.88f)), 0);

    // A 59.94 Hz mode counts as 60: exact Hz tie, the earlier mode is kept.
    const std::vector<DisplayMode> ntsc = {
        Mode(1920, 1080, 59.94f),
        Mode(1920, 1080, 60.0f),
    };
    CHECK_EQ(SelectClosestDisplayMode(ntsc, Mode(1920, 1080, 60.0f)), 0);
}

void test_select_closest_any_rate()
{
    // Target rate below 1 Hz means "any rate": refresh is ignored, SDL's order wins.
    const std::vector<DisplayMode> modes = {
        Mode(1920, 1080, 144.0f),
        Mode(1920, 1080, 60.0f),
    };
    CHECK_EQ(SelectClosestDisplayMode(modes, Mode(1920, 1080, 0.0f)), 0);
    CHECK_EQ(SelectClosestDisplayMode(modes, Mode(1920, 1080, 0.5f)), 0);
    // With a real target rate the 60 Hz mode is picked.
    CHECK_EQ(SelectClosestDisplayMode(modes, Mode(1920, 1080, 60.0f)), 1);
}

void test_select_closest_density_tie_break()
{
    // Same logical size and rate: pixel density decides (Retina 2x vs 1x).
    const std::vector<DisplayMode> modes = {
        Mode(1440, 900, 60.0f, 1.0f),
        Mode(1440, 900, 60.0f, 2.0f),
    };
    // Retina desktop (density 2): native 2x wins over the 1x duplicate listed first.
    CHECK_EQ(SelectClosestDisplayMode(modes, Mode(1440, 900, 60.0f, 2.0f)), 1);
    // Only an explicit 1x target picks the 1x mode.
    CHECK_EQ(SelectClosestDisplayMode(modes, Mode(1440, 900, 60.0f, 1.0f)), 0);

    // Native target (density <= 0 or NaN, desktop unknown): the highest density wins
    // in either list order.
    const std::vector<DisplayMode> retina_first = {
        Mode(1440, 900, 60.0f, 2.0f),
        Mode(1440, 900, 60.0f, 1.0f),
    };
    for (const float native : {0.0f, -1.0f, std::numeric_limits<float>::quiet_NaN()})
    {
        CHECK_EQ(SelectClosestDisplayMode(modes, Mode(1440, 900, 60.0f, native)), 1);
        CHECK_EQ(SelectClosestDisplayMode(retina_first, Mode(1440, 900, 60.0f, native)), 0);
    }
    CHECK_EQ(SelectClosestDisplayMode(retina_first, Mode(1440, 900, 60.0f, 1.0f)), 1);
    // Native never outranks size or refresh.
    const std::vector<DisplayMode> sized = {
        Mode(1280, 800, 60.0f, 2.0f),
        Mode(1440, 900, 120.0f, 2.0f),
        Mode(1440, 900, 60.0f, 1.0f),
    };
    CHECK_EQ(SelectClosestDisplayMode(sized, Mode(1440, 900, 60.0f, 0.0f)), 2);

    // Density never outranks refresh.
    const std::vector<DisplayMode> mixed = {
        Mode(1440, 900, 120.0f, 2.0f),
        Mode(1440, 900, 60.0f, 1.0f),
    };
    CHECK_EQ(SelectClosestDisplayMode(mixed, Mode(1440, 900, 60.0f, 2.0f)), 1);

    // Full tie: the earlier mode is kept.
    const std::vector<DisplayMode> same = {
        Mode(1440, 900, 60.0f, 2.0f),
        Mode(1440, 900, 60.0f, 2.0f),
    };
    CHECK_EQ(SelectClosestDisplayMode(same, Mode(1440, 900, 60.0f, 2.0f)), 0);
}

void test_framebuffer_scale()
{
    CHECK_NEAR(ComputeFramebufferScale(2880, 1440), 2.0, 1e-6); // Retina 2x
    CHECK_NEAR(ComputeFramebufferScale(1920, 1920), 1.0, 1e-6); // 1x
    CHECK_NEAR(ComputeFramebufferScale(2160, 1440), 1.5, 1e-6); // fractional (Windows/Linux 150%)

    // Minimized or not created yet: 1, never 0 / inf / NaN.
    CHECK_NEAR(ComputeFramebufferScale(0, 1440), 1.0, 1e-6);
    CHECK_NEAR(ComputeFramebufferScale(2880, 0), 1.0, 1e-6);
    CHECK_NEAR(ComputeFramebufferScale(0, 0), 1.0, 1e-6);
    CHECK_NEAR(ComputeFramebufferScale(-2880, 1440), 1.0, 1e-6);
    CHECK_NEAR(ComputeFramebufferScale(2880, -1440), 1.0, 1e-6);
}

void test_main_window_filters()
{
    int main_storage = 0;
    int other_storage = 0;
    const void* main_window = &main_storage;
    const void* other_window = &other_storage;

    // No main window: nothing matches, not even a null event window.
    CHECK(!IsMainWindow(nullptr, nullptr));
    CHECK(!IsMainWindow(nullptr, other_window));
    CHECK(IsMainWindow(main_window, main_window));
    CHECK(!IsMainWindow(main_window, other_window));
    CHECK(!IsMainWindow(main_window, nullptr));

    CHECK(!IsMainWindowId(0, 0));
    CHECK(!IsMainWindowId(0, 7));
    CHECK(IsMainWindowId(3, 3));
    CHECK(!IsMainWindowId(3, 4));
    CHECK(!IsMainWindowId(3, 0));

    static_assert(!IsMainWindowId(0, 0));
    static_assert(IsMainWindowId(1, 1));
}

void test_minimize_on_focus_loss()
{
    // macOS fullscreen lives in its own Space: never minimize it.
    CHECK(!MinimizeOnFocusLoss(Backend::MacOS, WindowMode::Fullscreen));
    CHECK(!MinimizeOnFocusLoss(Backend::MacOS, WindowMode::Borderless));
    CHECK(!MinimizeOnFocusLoss(Backend::MacOS, WindowMode::Windowed));

    CHECK(MinimizeOnFocusLoss(Backend::Linux, WindowMode::Fullscreen));
    CHECK(MinimizeOnFocusLoss(Backend::Linux, WindowMode::Borderless));
    CHECK(!MinimizeOnFocusLoss(Backend::Linux, WindowMode::Windowed));

    CHECK(!MinimizeOnFocusLoss(Backend::Null, WindowMode::Fullscreen));
    CHECK(!MinimizeOnFocusLoss(Backend::Null, WindowMode::Borderless));
    CHECK(!MinimizeOnFocusLoss(Backend::Null, WindowMode::Windowed));
}

void test_clamp_window_size_to_bounds()
{
    // Air M1 (#27 Owner test): a 2560x1600 vid_mode on a 1440x875-point usable area.
    WindowSize s = ClampWindowSizeToBounds({2560, 1600}, {1440, 875});
    CHECK_EQ(s.width, 1440);
    CHECK_EQ(s.height, 875);

    // 2560x1600 on a 1680x1050-point usable area (scaled "more space" Retina setting).
    s = ClampWindowSizeToBounds({2560, 1600}, {1680, 1050});
    CHECK_EQ(s.width, 1680);
    CHECK_EQ(s.height, 1050);

    // Fits: unchanged, never grown.
    s = ClampWindowSizeToBounds({1280, 720}, {1680, 1050});
    CHECK_EQ(s.width, 1280);
    CHECK_EQ(s.height, 720);

    // Each axis on its own: only the height is too large.
    s = ClampWindowSizeToBounds({1600, 1200}, {1680, 1000});
    CHECK_EQ(s.width, 1600);
    CHECK_EQ(s.height, 1000);

    // Unknown bounds (0 / negative) leave that axis unchanged.
    s = ClampWindowSizeToBounds({2560, 1600}, {0, 1050});
    CHECK_EQ(s.width, 2560);
    CHECK_EQ(s.height, 1050);
    s = ClampWindowSizeToBounds({2560, 1600}, {-1, -1});
    CHECK_EQ(s.width, 2560);
    CHECK_EQ(s.height, 1600);

    // Exactly the usable size stays.
    s = ClampWindowSizeToBounds({1440, 875}, {1440, 875});
    CHECK_EQ(s.width, 1440);
    CHECK_EQ(s.height, 875);

    static_assert(ClampWindowSizeToBounds({2560, 1600}, {1680, 1050}).width == 1680);
    static_assert(ClampWindowSizeToBounds({800, 600}, {1680, 1050}).height == 600);
}

void test_window_policy()
{
    // macOS: never borderless at creation (Cocoa pins FullScreenNone), Retina drawable,
    // fullscreen = desktop Space (no exclusive CGDisplayMode switch, stays resizable).
    constexpr WindowPolicy mac = WindowPolicyFor(Backend::MacOS);
    static_assert(!mac.create_borderless && mac.high_pixel_density && mac.fullscreen_space);
    CHECK(!mac.create_borderless);
    CHECK(mac.high_pixel_density);
    CHECK(mac.fullscreen_space);

    // Linux / null: SDL2 parity — borderless at creation, drawable == window, exclusive mode.
    for (const Backend backend : {Backend::Linux, Backend::Null})
    {
        const WindowPolicy policy = WindowPolicyFor(backend);
        CHECK(policy.create_borderless);
        CHECK(!policy.high_pixel_density);
        CHECK(!policy.fullscreen_space);
    }
}

void test_resolve_window_mode()
{
    // macOS: no code path reaches an exclusive mode switch.
    CHECK(ResolveWindowMode(Backend::MacOS, WindowMode::Fullscreen) == WindowMode::Borderless);
    CHECK(ResolveWindowMode(Backend::MacOS, WindowMode::Borderless) == WindowMode::Borderless);
    CHECK(ResolveWindowMode(Backend::MacOS, WindowMode::Windowed) == WindowMode::Windowed);
    static_assert(ResolveWindowMode(Backend::MacOS, WindowMode::Fullscreen) == WindowMode::Borderless);

    // Linux keeps exclusive fullscreen; every other mode is passed through.
    for (const Backend backend : {Backend::Linux, Backend::Null})
    {
        for (const WindowMode mode : {WindowMode::Windowed, WindowMode::Borderless, WindowMode::Fullscreen})
            CHECK(ResolveWindowMode(backend, mode) == mode);
    }

    // The resolved macOS fullscreen never minimizes on focus loss either (Cmd-Tab in a Space).
    CHECK(!MinimizeOnFocusLoss(Backend::MacOS, ResolveWindowMode(Backend::MacOS, WindowMode::Fullscreen)));
    CHECK(MinimizeOnFocusLoss(Backend::Linux, ResolveWindowMode(Backend::Linux, WindowMode::Fullscreen)));
}

void test_can_grab_mouse_now()
{
    // Arguments: mode, has_focus, minimized, buttons_down, cursor_in_client.
    for (const WindowMode mode : {WindowMode::Windowed, WindowMode::Borderless, WindowMode::Fullscreen})
    {
        CHECK(!CanGrabMouseNow(mode, false, false, false, true)); // unfocused
        CHECK(!CanGrabMouseNow(mode, true, true, false, true));   // minimized
        CHECK(!CanGrabMouseNow(mode, false, true, false, true));
    }

    // Windowed: wait while the user may be dragging the title bar or a border.
    CHECK(!CanGrabMouseNow(WindowMode::Windowed, true, false, true, true));   // button held
    CHECK(!CanGrabMouseNow(WindowMode::Windowed, true, false, false, false)); // cursor outside
    CHECK(!CanGrabMouseNow(WindowMode::Windowed, true, false, true, false));
    CHECK(CanGrabMouseNow(WindowMode::Windowed, true, false, false, true));

    // Fullscreen grabs as soon as it is focused.
    CHECK(CanGrabMouseNow(WindowMode::Fullscreen, true, false, true, false));
    CHECK(CanGrabMouseNow(WindowMode::Fullscreen, true, false, false, true));
    CHECK(CanGrabMouseNow(WindowMode::Borderless, true, false, true, false));
}

void test_resolve_render_target_size()
{
    // Fullscreen honors the requested `vid_mode` instead of forcing a 3360x2100 Retina Space drawable.
    const RenderTargetSize drawable_3360{3360, 2100};
    auto r = ResolveRenderTargetSize(true, {1152, 720}, drawable_3360);
    CHECK(r.width == 1152 && r.height == 720);
    r = ResolveRenderTargetSize(true, {1680, 1050}, drawable_3360);
    CHECK(r.width == 1680 && r.height == 1050);
    r = ResolveRenderTargetSize(true, {2560, 1600}, drawable_3360);
    CHECK(r.width == 2560 && r.height == 1600);
    // Degenerate mode falls back to drawable.
    r = ResolveRenderTargetSize(true, {0, 0}, drawable_3360);
    CHECK(r.width == 3360 && r.height == 2100);

    // Windowed tracks the drawable directly (Retina 2x sharp rendering).
    r = ResolveRenderTargetSize(false, {1280, 720}, {2560, 1440});
    CHECK(r.width == 2560 && r.height == 1440);
    // Headless / hidden window (0x0 drawable) falls back to requested logical size.
    r = ResolveRenderTargetSize(false, {1280, 720}, {0, 0});
    CHECK(r.width == 1280 && r.height == 720);
}

void test_fullscreen_space_state_machine()
{
    using S = FullscreenSpaceState;

    // 1. Startup: Windowed -> Entering; Frame-1 intermediate event does NOT abort fullscreen.
    static_assert(AdvanceSpaceStateOnCommand(S::Windowed, true, false, true, true) == S::Entering);
    CHECK(AdvanceSpaceStateOnCommand(S::Windowed, true, false, true, true) == S::Entering);
    auto d = ReconcileFullscreenSpace(S::Entering, true, false);
    CHECK(d.next_state == S::Entering && !d.adopt_fullscreen_from_os && !d.adopt_windowed_from_os);
    d = ReconcileFullscreenSpace(S::Entering, true, true);
    CHECK(d.next_state == S::Active && !d.adopt_fullscreen_from_os && !d.adopt_windowed_from_os);

    // 2. OS green-button exit from Active adopts Windowed.
    d = ReconcileFullscreenSpace(S::Active, true, false);
    CHECK(d.next_state == S::Windowed && !d.adopt_fullscreen_from_os && d.adopt_windowed_from_os);

    // 3. Options Fullscreen -> Windowed: Active -> Leaving; intermediate event does NOT snap back.
    static_assert(AdvanceSpaceStateOnCommand(S::Active, false, true, true, true) == S::Leaving);
    CHECK(AdvanceSpaceStateOnCommand(S::Active, false, true, true, true) == S::Leaving);
    d = ReconcileFullscreenSpace(S::Leaving, false, true);
    CHECK(d.next_state == S::Leaving && !d.adopt_fullscreen_from_os && !d.adopt_windowed_from_os);
    d = ReconcileFullscreenSpace(S::Leaving, false, false);
    CHECK(d.next_state == S::Windowed && !d.adopt_fullscreen_from_os && !d.adopt_windowed_from_os);

    // 4. OS green-button enter from Windowed adopts Fullscreen.
    d = ReconcileFullscreenSpace(S::Windowed, false, true);
    CHECK(d.next_state == S::Active && d.adopt_fullscreen_from_os && !d.adopt_windowed_from_os);

    // 5. Failed SetMode (enter and exit) keeps the actual window state.
    static_assert(AdvanceSpaceStateOnCommand(S::Windowed, true, false, true, false) == S::Windowed);
    CHECK(AdvanceSpaceStateOnCommand(S::Windowed, true, false, true, false) == S::Windowed);
    static_assert(AdvanceSpaceStateOnCommand(S::Active, false, true, true, false) == S::Active);
    CHECK(AdvanceSpaceStateOnCommand(S::Active, false, true, true, false) == S::Active);
    static_assert(AdvanceSpaceStateOnCommand(S::Entering, true, false, true, false) == S::Windowed);
    CHECK(AdvanceSpaceStateOnCommand(S::Entering, true, false, true, false) == S::Windowed);

    // 6. Windowed / Leaving do NOT fabricate Entering before SetMode runs.
    d = ReconcileFullscreenSpace(S::Windowed, true, false);
    CHECK(d.next_state == S::Windowed && !d.adopt_fullscreen_from_os && !d.adopt_windowed_from_os);
    d = ReconcileFullscreenSpace(S::Leaving, true, false);
    CHECK(d.next_state == S::Leaving && !d.adopt_fullscreen_from_os && !d.adopt_windowed_from_os);

    // 7. set_mode_executed == false preserves current across all 4 states.
    for (const S s : {S::Windowed, S::Entering, S::Active, S::Leaving})
    {
        CHECK(AdvanceSpaceStateOnCommand(s, true, false, false, true) == s);
        CHECK(AdvanceSpaceStateOnCommand(s, false, true, false, false) == s);
    }

    // 8. Style switched to windowed while Entering and OS already entered Space: adopt Active.
    d = ReconcileFullscreenSpace(S::Entering, false, true);
    CHECK(d.next_state == S::Active && d.adopt_fullscreen_from_os && !d.adopt_windowed_from_os);
}
} // namespace

int main()
{
    test_normalize_refresh_rate();
    test_select_closest_empty();
    test_select_closest_exact_match();
    test_select_closest_size_beats_refresh();
    test_select_closest_refresh_tie_break();
    test_select_closest_any_rate();
    test_select_closest_density_tie_break();
    test_framebuffer_scale();
    test_main_window_filters();
    test_minimize_on_focus_loss();
    test_can_grab_mouse_now();
    test_clamp_window_size_to_bounds();
    test_window_policy();
    test_resolve_window_mode();
    test_resolve_render_target_size();
    test_fullscreen_space_state_machine();
    return xr_test::finish("platform_display_math");
}
