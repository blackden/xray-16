#pragma once

// L2 `render` (M3.4 #36, #214): viewport gamma / brightness / contrast / colour balance as a
// post-process pass instead of the OS gamma ramp. The backend packs these settings into the two
// shader uniforms of `res/gamedata/shaders/gl/color_grading.h`; GradeChannel() is the CPU
// reference of that shader math (unit tests, null backend).
//
// The curve is the one the old gamma ramp used (`CGammaControl::GenLUT`), normalised to 0..1:
//   out = saturate((contrast / 2 + 0.5) * pow(in, 1 / gamma) + (brightness - contrast) / 4) * balance
// At the defaults (1, 1, 1, white balance) it is the identity, and the pass is skipped outright.

#include "xrCore/xrCore.h"

#include <algorithm>
#include <cmath>

namespace xray::render
{
struct ColorGrading
{
    float gamma{1.f};
    float brightness{1.f};
    float contrast{1.f};
    Fcolor balance{1.f, 1.f, 1.f, 1.f};

    [[nodiscard]] bool IsIdentity() const noexcept
    {
        return gamma == 1.f && brightness == 1.f && contrast == 1.f && balance.r == 1.f && balance.g == 1.f &&
               balance.b == 1.f;
    }
};

// Shader uniforms: `color_grading` = (1/gamma, contrast scale, offset, enabled) and
// `color_balance` = (r, g, b, 1).
struct ColorGradingUniforms
{
    float grading[4]{1.f, 1.f, 0.f, 0.f};
    float balance[4]{1.f, 1.f, 1.f, 1.f};

    [[nodiscard]] bool IsEnabled() const noexcept { return grading[3] != 0.f; }
};

// Lowest gamma the pass accepts; the console range is wider than the curve can use.
inline constexpr float COLOR_GRADING_MIN_GAMMA = 0.01f;

[[nodiscard]] inline ColorGradingUniforms MakeColorGradingUniforms(const ColorGrading& settings) noexcept
{
    ColorGradingUniforms u;
    if (settings.IsIdentity())
        return u; // disabled: the shader returns its input unchanged
    u.grading[0] = 1.f / std::max(settings.gamma, COLOR_GRADING_MIN_GAMMA);
    u.grading[1] = settings.contrast * 0.5f + 0.5f;
    u.grading[2] = (settings.brightness - settings.contrast) * 0.25f;
    u.grading[3] = 1.f;
    u.balance[0] = settings.balance.r;
    u.balance[1] = settings.balance.g;
    u.balance[2] = settings.balance.b;
    return u;
}

// CPU mirror of `apply_color_grading()` for one channel (0 = r, 1 = g, 2 = b).
[[nodiscard]] inline float GradeChannel(const ColorGradingUniforms& u, float value, int channel) noexcept
{
    if (!u.IsEnabled())
        return value;
    const float in = std::clamp(value, 0.f, 1.f);
    const float graded = std::pow(in, u.grading[0]) * u.grading[1] + u.grading[2];
    return std::clamp(graded * u.balance[channel], 0.f, 1.f);
}
} // namespace xray::render
