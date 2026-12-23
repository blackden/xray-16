#pragma once

// OpenGL renderer module (`renderer_r3`, M3.3 #35). Implemented by xrRender_GL.
#include "render/RendererModule.hpp"

namespace xray::render
{
RendererModule* GetOpenGLRendererModule();

namespace render_gl
{
// Legacy spelling kept for xr_3da until the L3 entry point moves (#39).
RendererModule* GetRendererModule();
} // namespace render_gl
} // namespace xray::render
