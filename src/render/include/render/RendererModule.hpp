#pragma once

// L2 `render` (M3.3 #35): renderer registration contract (was in xrEngine/EngineAPI.h).
// Modules: GetOpenGLRendererModule() — `renderer_r3`; GetNullRendererModule() — `renderer_null`.
// Global name kept for L3/L4 until M4.1.

#include "xrCore/xrCore.h"

#include <utility>

namespace xray::render
{
class IRenderBackend;
} // namespace xray::render

class XR_NOVTABLE RendererModule
{
public:
    virtual ~RendererModule() = default;
    virtual const xr_vector<std::pair<pcstr, int>>& ObtainSupportedModes() = 0;
    virtual bool CheckGameRequirements() = 0;
    virtual void SetupEnv(pcstr mode) = 0;
    virtual void ClearEnv() = 0;
    // Backend behind this module (non-owning, lives as long as the module). L3 binds it into its
    // IRenderFrontend after SetupEnv() (CEngineAPI::SelectRenderer) and ticks it every frame.
    virtual xray::render::IRenderBackend* GetRenderBackend() noexcept = 0;
};
