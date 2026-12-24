#pragma once

// L2 `ui_core` (M3.5 #37, #101): pure layout math of the UI, shared by UICore, the engine host
// and tests. The UI is authored on a 1024x768 logical canvas; widescreen layouts (`*_16.xml`)
// are picked by the render target aspect ratio and squeezed horizontally by `kx`. ComputeLayout()
// already maps the canvas to physical render-target pixels and CFontManager::GetFontTexName() picks
// `texture1600` by physical height, so auto HiDPI (`display_scale_auto == true`) keeps font scale
// at 1 while manual `ui_scale` overrides apply via EffectiveFontScale().

#include "xrCore/xr_types.h"

namespace xray::ui
{
constexpr float UI_BASE_WIDTH = 1024.0f;
constexpr float UI_BASE_HEIGHT = 768.0f;

// Safe range of the HiDPI UI scale factor (`ui_scale`).
constexpr float MIN_DISPLAY_SCALE = 0.5f;
constexpr float MAX_DISPLAY_SCALE = 4.0f;

// `configured` > 0: the user's `ui_scale`. <= 0 (auto): drawable/logical height ratio, else the
// width ratio, else 1 (missing or degenerate sizes). The result is clamped to
// [MIN_DISPLAY_SCALE, MAX_DISPLAY_SCALE]; NaN/inf give 1.
[[nodiscard]] float ResolveDisplayScale(float configured, int pixel_width, int pixel_height, int logical_width,
                                        int logical_height) noexcept;

struct UILayout
{
    float scale_x{1.0f}; // render pixels per logical UI unit
    float scale_y{1.0f};
    bool widescreen{false}; // aspect ratio wider than 4:3 (+0.01 tolerance)
    float kx{1.0f};         // horizontal squeeze of 4:3 art on a widescreen target (1 on 4:3)
};

// Layout of the 1024x768 canvas on a `pixel_width` x `pixel_height` render target (0 sizes are
// treated as 1 pixel).
[[nodiscard]] UILayout ComputeLayout(u32 pixel_width, u32 pixel_height) noexcept;

// `size` pixels authored at 1x, at the HiDPI scale (invalid scale -> 1).
[[nodiscard]] float ScaleFontPixels(float size, float display_scale) noexcept;

// Font scale multiplier derived from `display_scale`: returns 1 when `display_scale_auto` is
// true (because ComputeLayout and `texture1600` already scale to physical pixels), or the clamped
// explicit `ui_scale` override when `display_scale_auto` is false.
[[nodiscard]] float EffectiveFontScale(float display_scale, bool display_scale_auto) noexcept;

// IUIFont::SetScale of a UI font (#101). Device-independent fonts are already sized as a
// fraction of the render target height: 1. Pixel fonts draw their texture glyphs
// (`texture_pixels` high) times `display_scale`; an authored `size` (`authored_pixels`, 1x
// pixels, fonts.ltx) first resizes them to that height. Sizes <= 0 are ignored.
[[nodiscard]] float FontScale(bool device_independent, float authored_pixels, float texture_pixels,
                              float display_scale) noexcept;
} // namespace xray::ui
