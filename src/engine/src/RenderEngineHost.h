#pragma once

// L3 side of the L2 render host contract (M3.4 #36): the one object through which a render
// backend reaches `Device`, `g_pGameLevel`, `g_pGamePersistent` and `Console`. Bound into the
// renderer module by CEngineAPI::CreateRendererList() before the module's hardware tests run.

#include "render/RenderEngineHost.hpp"

namespace xray::engine
{
// Process-wide host (constructed on first use, lives until exit).
[[nodiscard]] render::IRenderEngineHost& GetRenderEngineHost();
} // namespace xray::engine
