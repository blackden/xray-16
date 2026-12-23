#include "platform/DisplayMath.hpp"

#include <cmath>
#include <cstdlib>

namespace xray::platform
{
int NormalizeRefreshRate(float hz) noexcept
{
    if (!(hz >= 1.0f)) // also catches NaN
        return 60;
    return static_cast<int>(std::lround(hz));
}

int SelectClosestDisplayMode(std::span<const DisplayMode> modes, const DisplayMode& target) noexcept
{
    const bool match_refresh = target.refresh_rate >= 1.0f;
    const int target_hz = NormalizeRefreshRate(target.refresh_rate);
    const bool native_density = !(target.pixel_density > 0.0f); // also catches NaN

    int best = -1;
    long best_size = 0;
    int best_hz = 0;
    float best_density = 0.0f;

    for (std::size_t i = 0; i < modes.size(); ++i)
    {
        const DisplayMode& mode = modes[i];
        const long size_delta = std::labs(static_cast<long>(mode.width) - target.width) +
                                std::labs(static_cast<long>(mode.height) - target.height);
        const int hz_delta = match_refresh ? std::abs(NormalizeRefreshRate(mode.refresh_rate) - target_hz) : 0;
        // Native: a higher density is a smaller key (2x beats 1x).
        const float density_delta =
            native_density ? -mode.pixel_density : std::fabs(mode.pixel_density - target.pixel_density);

        const bool better =
            best < 0 || size_delta < best_size ||
            (size_delta == best_size && (hz_delta < best_hz || (hz_delta == best_hz && density_delta < best_density)));
        if (better)
        {
            best = static_cast<int>(i);
            best_size = size_delta;
            best_hz = hz_delta;
            best_density = density_delta;
        }
    }
    return best;
}

float ComputeFramebufferScale(int pixels, int logical) noexcept
{
    if (pixels <= 0 || logical <= 0)
        return 1.0f;
    return static_cast<float>(pixels) / static_cast<float>(logical);
}
} // namespace xray::platform
