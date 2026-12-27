#pragma once

// L1 `platform`: pure display / window rules shared by the SDL backends and the
// engine (M2.5 #27). No SDL types, no state: unit-tested in `tests/platform/`.

#include "platform/IPlatform.hpp"

#include <cstdint>
#include <span>

namespace xray::platform
{
// Whole Hz for `vid_mode` tokens ("WxH (NHz)"): rounds the reported rate
// (59.94 -> 60, 119.88 -> 120, 144 stays 144). Built-in macOS panels may report
// 0 (unknown); anything below 1 Hz becomes 60.
int NormalizeRefreshRate(float hz) noexcept;

// Index of the mode in `modes` closest to `target`, -1 when `modes` is empty.
// Keys, in order: |dw| + |dh|; then |refresh - target refresh| on normalized Hz
// (skipped when the target rate is below 1 Hz: "any rate"); then
// |pixel_density - target density|, or, when the target density is not
// positive ("native"), the highest density (Retina 2x before 1x). Ties keep the
// earlier mode (SDL lists the best mode first).
int SelectClosestDisplayMode(std::span<const DisplayMode> modes, const DisplayMode& target) noexcept;

// Render-target pixels per logical window point (ImGui `DisplayFramebufferScale`);
// 1 when either size is not positive (minimized or not created yet).
float ComputeFramebufferScale(int pixels, int logical) noexcept;

// Main-window event filters. A missing main window (nullptr / id 0) never
// matches: SDL returns nullptr / 0 for unknown or destroyed windows.
constexpr bool IsMainWindow(const void* main_window, const void* window) noexcept
{
    return main_window != nullptr && window == main_window;
}

constexpr bool IsMainWindowId(std::uint32_t main_window_id, std::uint32_t window_id) noexcept
{
    return main_window_id != 0 && window_id == main_window_id;
}

// Logical window size (points).
struct WindowSize
{
    int width = 0;
    int height = 0;
};

// Render-target pixel dimensions.
struct RenderTargetSize
{
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

// Chooses the engine render-target size: fullscreen modes honor the requested `vid_mode`
// (and present blits to the full Space/swapchain drawable) so Retina Spaces do not force
// 3360x2100 shading; windowed modes track the drawable directly. Falls back if a size is 0.
constexpr RenderTargetSize ResolveRenderTargetSize(bool fullscreen_style, RenderTargetSize requested_mode,
                                                   RenderTargetSize drawable) noexcept
{
    if (fullscreen_style)
        return (requested_mode.width > 0 && requested_mode.height > 0) ? requested_mode : drawable;
    return (drawable.width > 0 && drawable.height > 0) ? drawable : requested_mode;
}

// Clamps a windowed size to the display's usable area (logical points, menu bar
// and Dock excluded), each axis on its own: macOS silently shrinks a window
// larger than that (2560x1600 on a 1440x900-point panel), and the render size
// would then disagree with the window. Never grows; a non-positive bound
// (unknown display) leaves that axis unchanged.
constexpr WindowSize ClampWindowSizeToBounds(WindowSize requested, WindowSize bounds) noexcept
{
    if (bounds.width > 0 && requested.width > bounds.width)
        requested.width = bounds.width;
    if (bounds.height > 0 && requested.height > bounds.height)
        requested.height = bounds.height;
    return requested;
}

// Per-backend window rules (#27 Owner test of PR #32 on macOS).
struct WindowPolicy
{
    // SDL_WINDOW_BORDERLESS at creation. Never on macOS: Cocoa then pins the
    // window to NSWindowCollectionBehaviorFullScreenNone for good (no Space);
    // windowed-borderless drops the border at runtime instead.
    bool create_borderless = false;
    // SDL_WINDOW_HIGH_PIXEL_DENSITY: the drawable is in physical pixels
    // (Retina 2x), sizes and mouse stay in logical points.
    bool high_pixel_density = false;
    // Fullscreen is a desktop Space: no exclusive display-mode switch (a
    // CGDisplayMode change froze 2560x1600), the window stays resizable and
    // bordered so Cocoa keeps FullScreenPrimary.
    bool fullscreen_space = false;
};

constexpr WindowPolicy WindowPolicyFor(Backend backend) noexcept
{
    if (backend == Backend::MacOS)
        return {false, true, true};
    return {true, false, false}; // SDL2 parity: drawable == window size, exclusive fullscreen
}

// The mode a backend really applies for `requested`: exclusive fullscreen
// becomes desktop fullscreen where fullscreen is a Space.
constexpr WindowMode ResolveWindowMode(Backend backend, WindowMode requested) noexcept
{
    if (requested == WindowMode::Fullscreen && WindowPolicyFor(backend).fullscreen_space)
        return WindowMode::Borderless;
    return requested;
}

// Tracks asynchronous macOS Cocoa fullscreen Space transitions so intermediate
// RESIZED / PIXEL_SIZE_CHANGED events before ENTER_FULLSCREEN / LEAVE_FULLSCREEN
// do not falsely flip `psDeviceMode.WindowStyle`.
enum class FullscreenSpaceState : std::uint8_t
{
    Windowed,
    Entering,
    Active,
    Leaving,
};

struct SpaceReconcileDecision
{
    FullscreenSpaceState next_state = FullscreenSpaceState::Windowed;
    bool adopt_fullscreen_from_os = false;
    bool adopt_windowed_from_os = false;
};

constexpr FullscreenSpaceState AdvanceSpaceStateOnCommand(FullscreenSpaceState current, bool command_fullscreen_space,
                                                          bool actual_window_is_fullscreen, bool set_mode_executed,
                                                          bool set_mode_succeeded) noexcept
{
    if (!set_mode_executed)
        return current;
    if (!set_mode_succeeded)
        return actual_window_is_fullscreen ? FullscreenSpaceState::Active : FullscreenSpaceState::Windowed;
    if (command_fullscreen_space)
        return actual_window_is_fullscreen ? FullscreenSpaceState::Active : FullscreenSpaceState::Entering;
    return actual_window_is_fullscreen ? FullscreenSpaceState::Leaving : FullscreenSpaceState::Windowed;
}

constexpr SpaceReconcileDecision ReconcileFullscreenSpace(FullscreenSpaceState current, bool style_is_fullscreen,
                                                          bool actual_window_is_fullscreen) noexcept
{
    if (style_is_fullscreen)
    {
        if (actual_window_is_fullscreen)
            return {FullscreenSpaceState::Active, false, false};
        if (current == FullscreenSpaceState::Active)
            return {FullscreenSpaceState::Windowed, false, true};
        if (current == FullscreenSpaceState::Entering)
            return {FullscreenSpaceState::Entering, false, false};
        // Windowed or Leaving before a SetMode(Borderless) command runs: keep current state.
        return {current, false, false};
    }
    if (!actual_window_is_fullscreen)
        return {FullscreenSpaceState::Windowed, false, false};
    if (current == FullscreenSpaceState::Leaving)
        return {FullscreenSpaceState::Leaving, false, false};
    return {FullscreenSpaceState::Active, true, false};
}

// Whether a fullscreen window should be minimized when the app loses focus.
// macOS fullscreen lives in its own Space: minimizing it fights Cmd-Tab and
// Space switching, so never there. Elsewhere only fullscreen modes minimize.
constexpr bool MinimizeOnFocusLoss(Backend backend, WindowMode mode) noexcept
{
    return backend != Backend::MacOS && backend != Backend::Null && mode != WindowMode::Windowed;
}

// Whether the mouse may be grabbed (confined / relative) right after the
// window became active. A windowed window waits until no button is held and
// the cursor is inside the client area: the user may be dragging the title bar
// or a border (grabbing then would hijack the drag). Fullscreen grabs at once.
constexpr bool CanGrabMouseNow(WindowMode mode, bool has_focus, bool minimized, bool buttons_down,
                               bool cursor_in_client) noexcept
{
    if (!has_focus || minimized)
        return false;
    return mode != WindowMode::Windowed || (!buttons_down && cursor_in_client);
}
} // namespace xray::platform
