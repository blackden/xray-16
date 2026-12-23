#pragma once

// L2 `devtools` (M3.6 #38): data behind `WeatherGatePanel` — why rain / leaves show or not at the
// camera (interior rain occlusion, #36). Implemented by L3 (`CEffect_Rain`, environment) or L4;
// devtools never includes the engine or game.

#include <cstdint>
#include <string>

namespace xray::devtools
{
struct WeatherGateSnapshot
{
    std::string weather;             // current weather section ("" = unknown)
    float rain_density = 0.0f;       // environment rain density, 0..1
    float hemi_visibility = 0.0f;    // legacy hemi_cube sky visibility at the camera, 0..1
    float sky_probe = 0.0f;          // upward sky-visibility probe (raycast), 0..1
    bool rain_visible = false;       // rain drops rendered this frame
    bool leaves_visible = false;     // falling leaves rendered this frame
    std::uint32_t born_attempts = 0; // rain drop spawn attempts since ResetCounters()
    std::uint32_t born_rejected = 0; // spawns rejected by the occlusion raycast
};

class IWeatherDebugSource
{
public:
    virtual ~IWeatherDebugSource() = default;

    // false: no level / weather loaded; `out` is left unspecified.
    virtual bool GetWeatherGateSnapshot(WeatherGateSnapshot& out) const = 0;
    virtual void ResetCounters() = 0;
};
} // namespace xray::devtools
