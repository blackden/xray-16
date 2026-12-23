// CTest `render_color_grading` (M3.4 #36): API-free render policies the OpenGL backend relies on.
// - Viewport colour grading (#214): the default settings disable the pass (exact identity), custom
//   settings follow the old OS gamma-ramp curve, and the null backend round-trips the values.
// - Context validation after sleep/wake (#168): which probe results force a device reset.

#include "common/xr_test.hpp"

#include "render/ColorGrading.hpp"
#include "render/ContextValidation.hpp"
#include "render/RenderBackendNull.hpp"

#include <cmath>

using namespace xray::render;

namespace
{
// The old CGammaControl::GenLUT curve for an 8-bit input `i`, normalised to 0..1 (16-bit ramp).
float legacy_ramp(const ColorGrading& g, int i, float balance)
{
    const float og = 1.f / g.gamma;
    const float B = g.brightness / 2.f;
    const float C = g.contrast / 2.f;
    const float c = (C + .5f) * std::pow(float(i) / 255.f, og) * 65535.f + (B - 0.5f) * 32768.f - C * 32768.f + 16384.f;
    return std::clamp(c * balance, 0.f, 65535.f) / 65535.f;
}

void test_identity_is_disabled_and_exact()
{
    const ColorGrading defaults{};
    CHECK(defaults.IsIdentity());

    const ColorGradingUniforms u = MakeColorGradingUniforms(defaults);
    CHECK(!u.IsEnabled());
    CHECK_EQ(u.grading[3], 0.f);

    // Disabled pass returns its input bit for bit, out-of-range HDR values included.
    for (const float v : {0.f, 1e-6f, 0.25f, 0.5f, 0.73f, 1.f, 1.5f, -0.1f})
        for (int ch = 0; ch < 3; ++ch)
            CHECK_EQ(GradeChannel(u, v, ch), v);

    // The analytic curve at the defaults is the identity too (no drift if the pass were on).
    for (int i = 0; i <= 255; i += 17)
        CHECK_NEAR(legacy_ramp(defaults, i, 1.f), float(i) / 255.f, 1e-4f);
}

void test_custom_values_follow_legacy_ramp()
{
    const ColorGrading settings{1.4f, 1.2f, 0.8f, Fcolor{1.f, 0.9f, 0.7f, 1.f}};
    CHECK(!settings.IsIdentity());

    const ColorGradingUniforms u = MakeColorGradingUniforms(settings);
    CHECK(u.IsEnabled());
    CHECK_NEAR(u.grading[0], 1.f / 1.4f, 1e-6f);
    CHECK_NEAR(u.grading[1], 0.8f * 0.5f + 0.5f, 1e-6f);
    CHECK_NEAR(u.grading[2], (1.2f - 0.8f) * 0.25f, 1e-6f);
    CHECK_NEAR(u.balance[1], 0.9f, 1e-6f);
    CHECK_NEAR(u.balance[2], 0.7f, 1e-6f);

    const float balance[3] = {settings.balance.r, settings.balance.g, settings.balance.b};
    for (int i = 0; i <= 255; i += 15)
        for (int ch = 0; ch < 3; ++ch)
            CHECK_NEAR(GradeChannel(u, float(i) / 255.f, ch), legacy_ramp(settings, i, balance[ch]), 2e-4f);

    // Brighter gamma lifts mid-tones, the output stays in 0..1.
    const ColorGradingUniforms bright = MakeColorGradingUniforms(ColorGrading{2.f, 1.f, 1.f});
    CHECK(GradeChannel(bright, 0.25f, 0) > 0.25f);
    CHECK_EQ(GradeChannel(bright, 1.f, 0), 1.f);
    CHECK_EQ(GradeChannel(MakeColorGradingUniforms(ColorGrading{1.f, 3.f, 1.f}), 0.9f, 0), 1.f);
    CHECK_EQ(GradeChannel(MakeColorGradingUniforms(ColorGrading{1.f, -3.f, 1.f}), 0.1f, 0), 0.f);
}

void test_degenerate_gamma_is_clamped()
{
    const ColorGradingUniforms u = MakeColorGradingUniforms(ColorGrading{0.f, 1.f, 1.f});
    CHECK(u.IsEnabled());
    CHECK(std::isfinite(u.grading[0]));
    CHECK_NEAR(u.grading[0], 1.f / COLOR_GRADING_MIN_GAMMA, 1e-3f);
    CHECK(std::isfinite(GradeChannel(u, 0.5f, 0)));
}

void test_balance_only_enables_pass()
{
    const ColorGrading tinted{1.f, 1.f, 1.f, Fcolor{1.f, 1.f, 0.5f, 1.f}};
    CHECK(!tinted.IsIdentity());
    const ColorGradingUniforms u = MakeColorGradingUniforms(tinted);
    CHECK(u.IsEnabled());
    CHECK_NEAR(GradeChannel(u, 0.6f, 0), 0.6f, 1e-6f);
    CHECK_NEAR(GradeChannel(u, 0.6f, 2), 0.3f, 1e-6f);
}

void test_null_backend_round_trip()
{
    const auto backend = CreateNullRenderBackend();
    CHECK(backend != nullptr);
    CHECK(backend->GetColorGrading().IsIdentity());
    CHECK(!MakeColorGradingUniforms(backend->GetColorGrading()).IsEnabled());

    backend->SetColorGrading(1.3f, 0.9f, 1.1f, Fcolor{0.8f, 1.f, 1.f, 1.f});
    const ColorGrading g = backend->GetColorGrading();
    CHECK_EQ(g.gamma, 1.3f);
    CHECK_EQ(g.brightness, 0.9f);
    CHECK_EQ(g.contrast, 1.1f);
    CHECK_EQ(g.balance.r, 0.8f);
    CHECK(MakeColorGradingUniforms(g).IsEnabled());

    backend->SetColorGrading(1.f, 1.f, 1.f, Fcolor{1.f, 1.f, 1.f, 1.f});
    CHECK(!MakeColorGradingUniforms(backend->GetColorGrading()).IsEnabled());
}

ContextWakeProbe healthy_probe()
{
    ContextWakeProbe p;
    p.context_present = true;
    p.context_current = true;
    p.reset_reported = false;
    p.framebuffer_ok = true;
    p.objects_alive = true;
    return p;
}

void test_context_wake_policy()
{
    CHECK(IsContextUsableAfterWake(healthy_probe()));
    CHECK(!IsContextUsableAfterWake(ContextWakeProbe{})); // nothing observed: not usable

    ContextWakeProbe p = healthy_probe();
    p.context_present = false;
    CHECK(!IsContextUsableAfterWake(p));

    p = healthy_probe();
    p.context_current = false; // could not be made current again
    CHECK(!IsContextUsableAfterWake(p));

    p = healthy_probe();
    p.reset_reported = true; // driver reset (robustness)
    CHECK(!IsContextUsableAfterWake(p));

    p = healthy_probe();
    p.framebuffer_ok = false; // default framebuffer incomplete
    CHECK(!IsContextUsableAfterWake(p));

    p = healthy_probe();
    p.objects_alive = false; // offscreen FBO / default VAO gone
    CHECK(!IsContextUsableAfterWake(p));

    static_assert(IsContextUsableAfterWake(ContextWakeProbe{true, true, false, true, true}));
}

void test_null_backend_wake_validation()
{
    const auto backend = CreateNullRenderBackend();
    CHECK(!backend->ValidateContextAfterWake()); // no device yet: must be (re)created

    RenderInitDesc desc{};
    desc.width = 320;
    desc.height = 200;
    CHECK(backend->Create(desc));
    CHECK(backend->ValidateContextAfterWake());
    CHECK(backend->ValidateContextAfterWake()); // repeated wake notifications are harmless
    CHECK(backend->BeginFrame());
    backend->EndFrame();
    CHECK(backend->ValidateContextAfterWake());

    backend->Destroy();
    CHECK(!backend->ValidateContextAfterWake());
}
} // namespace

int main()
{
    test_identity_is_disabled_and_exact();
    test_custom_values_follow_legacy_ramp();
    test_degenerate_gamma_is_clamped();
    test_balance_only_enables_pass();
    test_null_backend_round_trip();
    test_context_wake_policy();
    test_null_backend_wake_validation();
    return xr_test::finish("render_color_grading");
}
