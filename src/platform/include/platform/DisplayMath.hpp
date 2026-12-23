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
