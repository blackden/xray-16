// CTest `platform_display_math` (M2.5 #27): pure display / window rules from
// `platform/DisplayMath.hpp` — refresh-rate rounding, closest-mode selection,
// Retina framebuffer scale, main-window filters, focus-loss minimize and mouse grab.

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
    return xr_test::finish("platform_display_math");
}
