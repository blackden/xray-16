#pragma once

// L2 `render` (M3.3 #35): renderer registration contract (was in xrEngine/EngineAPI.h).
// Modules: GetOpenGLRendererModule() (`renderer_r3`), GetSdlGpuRendererModule() (`renderer_sdl_gpu`),
// GetNullRendererModule() (`renderer_null`). Global name kept for L3/L4 until M4.1.

#include "xrCore/xrCore.h"

#include <utility>

class IRender;
class IRenderFactory;
class CDUInterface;
class IUIRender;
class IDebugRender;

namespace xray::render
{
class IRenderBackend;
class IRenderEngineHost;
} // namespace xray::render

// Legacy factories a module exposes once SetupEnv() ran. L3 publishes them (GEnv until #39);
// the module itself never writes engine globals. Null fields: not provided by this module.
struct RendererModuleServices
{
    IRender* render{};
    IRenderFactory* factory{};
    CDUInterface* draw_utils{};
    IUIRender* ui{};
    IDebugRender* debug{};
};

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
    // Engine services for the backend (non-owning, outlives the module's use). L3 binds it before
    // ObtainSupportedModes(); nullptr unbinds.
    virtual void BindEngineHost(xray::render::IRenderEngineHost* host) noexcept = 0;
    [[nodiscard]] virtual RendererModuleServices GetServices() noexcept = 0;
};
