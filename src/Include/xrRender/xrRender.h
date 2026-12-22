#pragma once

#include "xrEngine/EngineAPI.h"

#ifdef XRAY_STATIC_BUILD
#define XRRENDER_GL_API
#else
#ifdef XRRENDER_GL_EXPORTS
#define XRRENDER_GL_API XR_EXPORT
#else
#define XRRENDER_GL_API XR_IMPORT
#endif
#endif

namespace xray::render
{
namespace render_gl
{
XRRENDER_GL_API RendererModule* GetRendererModule();
}
} // namespace xray::render
