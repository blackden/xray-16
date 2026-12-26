// L2 link stubs for standalone SDL_GPU CTest binaries (M5.A-7 #103):
// Provides the 5 L3-defined symbols without pulling L3 xrEngine into L2 tests.

#include "core/xrCore.h"
#include "core/xrstring.h"
#include "render/RenderTypes.hpp"

int ps_r__Supersample = 1;
float psHUD_FOV = 0.45f;
shared_str current_player_hud_sect{};

IRender_Light::~IRender_Light() = default;
IRender_Glow::~IRender_Glow() = default;
