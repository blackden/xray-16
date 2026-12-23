#pragma once

#include "xrCore/xr_types.h"

#include <limits>

// `psDeviceFlags` bits and `DeviceMode` (L2 `render`; was xrEngine/defines.h until M3.4 #36). The flags word
// itself is owned by L3 and reaches backends through RenderDeviceState::device_flags.

// psDeviceFlags
enum
{
    rsAlwaysActive = (1ul << 0ul),
    rsClearBB = (1ul << 1ul),
    rsVSync = (1ul << 2ul),
    rsWireframe = (1ul << 3ul),

    rsConstantFPS = (1ul << 4ul),
    rsDisableObjectsAsCrows = (1ul << 5ul),

    rsStatistic = (1ul << 6ul),
    rsCameraPos = (1ul << 7ul),
    rsShowFPS = (1ul << 8ul),
    rsShowFPSGraph = (1ul << 9ul),
    rsOcclusionDraw = (1ul << 10ul),

    rsDrawStatic = (1ul << 11ul),
    rsDrawDynamic = (1ul << 12ul),
    rsDrawDetails = (1ul << 13ul),
    rsDrawParticles = (1ul << 14ul),

    mtSound = (1ul << 15ul),
    mtPhysics = (1ul << 16ul),
    mtNetwork = (1ul << 17ul),
    mtParticles = (1ul << 18ul),

    // 20-32 bit - reserved to Editor
};

enum
{
    rsWindowed,
    rsWindowedBorderless,
    rsFullscreenBorderless, // windowed + topmost + window is scaled to desktop resolution + without borders = looks
                            // like fullscreen
    rsFullscreen,           // true, exclusive fullscreen
};

struct DeviceMode
{
    u32 Monitor;
    u32 WindowStyle;
    u32 Width;
    u32 Height;
    u32 RefreshRate;
    u32 BitsPerPixel;
};

// Near clip planes of the world and HUD viewports (was xrEngine/device.h).
constexpr float VIEWPORT_NEAR = 0.2f;
constexpr float HUD_VIEWPORT_NEAR = 0.05f;

// Registration priorities of the L3 message queues; IRenderEngineHost::AddRenderPhaseCallback()
// takes the same scale (was xrEngine/pure.h).
constexpr int REG_PRIORITY_LOW = 0x11111111;
constexpr int REG_PRIORITY_NORMAL = 0x22222222;
constexpr int REG_PRIORITY_HIGH = 0x33333333;
constexpr int REG_PRIORITY_CAPTURE = 0x7fffffff;
constexpr int REG_PRIORITY_INVALID = std::numeric_limits<int>::lowest();

// psHUD_Flags bits (owned by L3, reach backends through RenderDeviceState::hud_flags; was xrEngine/CustomHUD.h)
#define HUD_CROSSHAIR (1 << 0)
#define HUD_CROSSHAIR_DIST (1 << 1)
#define HUD_WEAPON (1 << 2)
#define HUD_INFO (1 << 3)
#define HUD_DRAW (1 << 4)
#define HUD_CROSSHAIR_RT (1 << 5)
#define HUD_WEAPON_RT (1 << 6)
#define HUD_CROSSHAIR_DYNAMIC (1 << 7)
#define HUD_BINOCULAR_VISION (1 << 8)
#define HUD_CROSSHAIR_RT2 (1 << 9)
#define HUD_DRAW_RT (1 << 10)
#define HUD_WEAPON_RT2 (1 << 11)
#define HUD_DRAW_RT2 (1 << 12)
#define HUD_LEFT_HANDED (1 << 13)
