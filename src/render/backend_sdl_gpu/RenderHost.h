#pragma once

// Backend-wide access to the L3 engine services (M3.4 #36). Bound by
// RGLRendererModule::BindEngineHost() (xrRender_GL.cpp), which L3 calls before any other module
// entry point (CEngineAPI::CreateRendererList), and unbound when L3 passes nullptr.

#include "render/RenderEngineHost.hpp"
#include "render/RenderEnvironment.hpp"

namespace xray::render::RENDER_NAMESPACE
{
extern IRenderEngineHost* g_engine_host;
extern RenderDeviceState* g_device_state;

inline IRenderEngineHost& RHost()
{
    VERIFY(g_engine_host);
    return *g_engine_host;
}

inline RenderDeviceState& RDevice()
{
    VERIFY(g_device_state);
    return *g_device_state;
}

inline IEnvironmentSource& REnv()
{
    return RHost().Environment();
}
} // namespace xray::render::RENDER_NAMESPACE
