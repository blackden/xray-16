#pragma once

// Moved to L2 `render` (M3.4 #36); kept so L3/L4 includes resolve unchanged.
// The UI font contract is the separate L2 `ui_core` type `IUIFont` (M3.5 #37): `render` and
// `ui_core` must not see each other (rule L2->L2), so the L3 `CGameFont` implements both.
#include "Include/xrRender/IGameFont.hpp"
