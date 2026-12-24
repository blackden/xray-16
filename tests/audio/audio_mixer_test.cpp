// L2 `audio` (M4.2 #51): pure HRTF mode normalization / request mapping and emitter
// priority math (`AudioTypes.hpp`). No OpenAL device or Core initialization needed.

#include "common/xr_test.hpp"

#include "audio/AudioTypes.hpp"

#include <cmath>
#include <cstdint>
#include <limits>

namespace
{
using xray::audio::ComputeEmitterPriority;
using xray::audio::HrtfMode;
using xray::audio::HrtfModeName;
using xray::audio::HrtfRequest;
using xray::audio::NormalizeHrtfMode;
using xray::audio::ResolveHrtfRequest;

void test_hrtf_mode_mapping()
{
    static_assert(NormalizeHrtfMode(0) == HrtfMode::Auto);
    static_assert(NormalizeHrtfMode(1) == HrtfMode::On);
    static_assert(NormalizeHrtfMode(2) == HrtfMode::Off);
    static_assert(NormalizeHrtfMode(3) == HrtfMode::Auto);
    static_assert(NormalizeHrtfMode(std::numeric_limits<std::uint32_t>::max()) == HrtfMode::Auto);

    static_assert(ResolveHrtfRequest(HrtfMode::Auto) == HrtfRequest::DontCare);
    static_assert(ResolveHrtfRequest(HrtfMode::On) == HrtfRequest::Enable);
    static_assert(ResolveHrtfRequest(HrtfMode::Off) == HrtfRequest::Disable);

    CHECK(NormalizeHrtfMode(0) == HrtfMode::Auto);
    CHECK(NormalizeHrtfMode(1) == HrtfMode::On);
    CHECK(NormalizeHrtfMode(2) == HrtfMode::Off);
    for (const std::uint32_t invalid : {3u, 4u, 99u, std::numeric_limits<std::uint32_t>::max()})
        CHECK(NormalizeHrtfMode(invalid) == HrtfMode::Auto);

    CHECK(ResolveHrtfRequest(HrtfMode::Auto) == HrtfRequest::DontCare);
    CHECK(ResolveHrtfRequest(HrtfMode::On) == HrtfRequest::Enable);
    CHECK(ResolveHrtfRequest(HrtfMode::Off) == HrtfRequest::Disable);

    CHECK_STR(HrtfModeName(HrtfMode::Auto), "auto");
    CHECK_STR(HrtfModeName(HrtfMode::On), "on");
    CHECK_STR(HrtfModeName(HrtfMode::Off), "off");
}

void test_priority_2d_unattenuated()
{
    // 2D voice stored at (0,0,0) while listener is far away (~707 m): must not attenuate.
    constexpr float kSmoothVol = 0.8f;
    constexpr float kScale = 1.25f;
    constexpr float kFarDist = 707.10678f;

    const float p2dIdle = ComputeEmitterPriority(true, false, kSmoothVol, kScale, kFarDist, 1.0f, 1.0f);
    const float p2dPlaying = ComputeEmitterPriority(true, true, kSmoothVol, kScale, kFarDist, 1.0f, 1.0f);

    CHECK_NEAR(p2dIdle, kSmoothVol * kScale, 1e-6);
    CHECK_NEAR(p2dPlaying, kSmoothVol * kScale * 1.15f, 1e-6);

    // Must outrank 3D voices of equal volume/scale at 5m..50m.
    for (const float dist3d : {5.0f, 15.0f, 50.0f})
    {
        const float p3dIdle = ComputeEmitterPriority(false, false, kSmoothVol, kScale, dist3d, 1.0f, 1.0f);
        const float p3dPlaying = ComputeEmitterPriority(false, true, kSmoothVol, kScale, dist3d, 1.0f, 1.0f);
        CHECK(p2dIdle > p3dIdle);
        CHECK(p2dPlaying > p3dPlaying);
    }
}

void test_priority_3d_degenerate_inputs()
{
    constexpr float kSmoothVol = 0.6f;
    constexpr float kScale = 1.5f;
    constexpr float kExpected = kSmoothVol * kScale;

    struct DegenerateCase
    {
        float dist;
        float minDist;
        float rolloff;
    };
    const DegenerateCase cases[] = {
        {0.0f, 1.0f, 1.0f},
        {25.0f, 1.0f, 0.0f},
        {0.0f, 1.0f, 0.0f},
        {1e-6f, 1.0f, 1e-2f},
    };

    for (const auto& c : cases)
    {
        const float p = ComputeEmitterPriority(false, false, kSmoothVol, kScale, c.dist, c.minDist, c.rolloff);
        CHECK(std::isfinite(p));
        CHECK_NEAR(p, kExpected, 1e-5);
    }
}

void test_priority_3d_clamp_and_monotonic()
{
    constexpr float kSmoothVol = 1.0f;
    constexpr float kScale = 1.0f;
    constexpr float kMinDist = 2.0f;
    constexpr float kRolloff = 1.0f;

    // Inside minDistance / rolloff: attenuation clamps to 1.0.
    for (const float d : {0.25f, 1.0f, 2.0f})
        CHECK_NEAR(ComputeEmitterPriority(false, false, kSmoothVol, kScale, d, kMinDist, kRolloff), 1.0f, 1e-6);

    // Beyond minDistance / rolloff: clamped to [0, 1] and strictly decreasing.
    float prev = 1.0f;
    for (const float d : {3.0f, 5.0f, 10.0f, 25.0f, 100.0f, 1000.0f})
    {
        const float p = ComputeEmitterPriority(false, false, kSmoothVol, kScale, d, kMinDist, kRolloff);
        CHECK(p >= 0.0f && p <= 1.0f);
        CHECK(p < prev);
        prev = p;
    }

    // Zero minDistance clamps to 0.0.
    CHECK_NEAR(ComputeEmitterPriority(false, false, kSmoothVol, kScale, 10.0f, 0.0f, kRolloff), 0.0f, 1e-6);
}

void test_priority_playing_hysteresis()
{
    // Playing voices receive a 1.15x boost over non-playing ties (both 2D and 3D).
    const float idle2d = ComputeEmitterPriority(true, false, 0.75f, 1.0f, 200.0f, 1.0f, 1.0f);
    const float play2d = ComputeEmitterPriority(true, true, 0.75f, 1.0f, 200.0f, 1.0f, 1.0f);
    CHECK_NEAR(play2d, idle2d * 1.15f, 1e-6);

    const float idle3d = ComputeEmitterPriority(false, false, 0.75f, 1.0f, 10.0f, 1.0f, 1.0f);
    const float play3d = ComputeEmitterPriority(false, true, 0.75f, 1.0f, 10.0f, 1.0f, 1.0f);
    CHECK_NEAR(play3d, idle3d * 1.15f, 1e-6);

    // A playing voice at slightly lower raw volume still beats a tied-ish newcomer.
    const float slightlyLouderIdle = ComputeEmitterPriority(false, false, 0.80f, 1.0f, 10.0f, 1.0f, 1.0f);
    CHECK(play3d > slightlyLouderIdle);
}
} // namespace

int main()
{
    test_hrtf_mode_mapping();
    test_priority_2d_unattenuated();
    test_priority_3d_degenerate_inputs();
    test_priority_3d_clamp_and_monotonic();
    test_priority_playing_hysteresis();

    return xr_test::finish("audio_mixer");
}
