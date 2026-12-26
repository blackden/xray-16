#pragma once
#if defined(USE_SDL_GPU)
#include "SdlGpuStdafx.h"
#else

// L2 `render` / backend_opengl precompiled header. L0 + render contracts only (M3.4 #36): the L3
// engine reaches the backend through RenderHost.h (IRenderEngineHost), never through its headers.
#include "Common/Common.hpp"
#include "xrCore/xrCore.h"
#include "xrCore/_std_extensions.h"
#include "xrCore/log.h"
#include "xrCore/FS.h"
#include "vfs/vfs.h"
#include "cdb/xrXRC.h"
#include "cdb/xr_collide_defs.h"
#include "cdb/xr_area.h"
#include "xrCore/_obb.h"
#include "xrCommon/xr_list.h"
#include "xrCore/Threading/Task.hpp"

#include <SDL3/SDL.h>
#include <imgui.h>

#include "render/vis_common.h"
#include "Include/xrRender/IRender.h"
#include "Include/xrRender/IRenderable.h"
#include "Include/xrRender/DeviceFlags.h"
#include "Include/xrRender/ShadersExternalData.h"

#include "xrParticles/psystem.h"

#include "RenderHost.h"

#include "glad/gl.h"
#include <SDL3/SDL_opengl.h>
#include <SDL3/SDL_opengl_glext.h>

// M3.6 #38: CHK_GL also records failures into the backend-neutral GL error ring
// (`render/RenderDebug.hpp`, dev tools "Renderer Playground" event log). Redefined before any
// backend header so their inline bodies expand this version. DEBUG keeps the assert and always
// captures; other builds call glGetError only while L3 enables capture (dev tools visible).
#include "render/RenderDebug.hpp"
#undef CHK_GL
#ifdef DEBUG
#define CHK_GL(expr)                                                                                                   \
    do                                                                                                                 \
    {                                                                                                                  \
        static bool ignoreAlways = false;                                                                              \
        expr;                                                                                                          \
        const GLenum chk_gl_err_ = glGetError();                                                                       \
        if (chk_gl_err_ != GL_NO_ERROR)                                                                                \
        {                                                                                                              \
            ::xray::render::GetGLErrorRing().Push(chk_gl_err_, #expr, __FILE__, __LINE__);                             \
            if (!ignoreAlways)                                                                                         \
                xrDebug::Fail(ignoreAlways, DEBUG_INFO, #expr, (long)chk_gl_err_);                                     \
        }                                                                                                              \
    } while (false)
#else
#define CHK_GL(expr)                                                                                                   \
    do                                                                                                                 \
    {                                                                                                                  \
        expr;                                                                                                          \
        if (::xray::render::GetGLErrorRing().IsCaptureEnabled())                                                       \
        {                                                                                                              \
            const GLenum chk_gl_err_ = glGetError();                                                                   \
            if (chk_gl_err_ != GL_NO_ERROR)                                                                            \
                ::xray::render::GetGLErrorRing().Push(chk_gl_err_, #expr, __FILE__, __LINE__);                         \
        }                                                                                                              \
    } while (false)
#endif

#define R_GL 0
#define R_R1 1
#define R_R2 2
#define R_R3 3
#define R_R4 4
#define RENDER R_GL

#include "gl/CommonTypes.h"

#include "gl/glHW.h"
#include "shared/Debug/dxPixEventWrapper.h"

#include "shared/Shader.h"

#include "shared/R_Backend.h"
#include "shared/R_Backend_Runtime.h"

#include "shared/Blender.h"
#include "shared/Blender_CLSID.h"

#include "Common/_d3d_extensions.h"

#include "shared/ResourceManager.h"
#include "shared/xrRender_console.h"

#include "r2.h"
#include "gl_rendertarget.h"

namespace xray::render::RENDER_NAMESPACE
{
IC void jitter(CBlender_Compile& C)
{
    C.r_Sampler("jitter0", JITTER(0), true, D3DTADDRESS_WRAP, D3DTEXF_POINT, D3DTEXF_NONE, D3DTEXF_POINT);
    C.r_Sampler("jitter1", JITTER(1), true, D3DTADDRESS_WRAP, D3DTEXF_POINT, D3DTEXF_NONE, D3DTEXF_POINT);
    C.r_Sampler("jitter2", JITTER(2), true, D3DTADDRESS_WRAP, D3DTEXF_POINT, D3DTEXF_NONE, D3DTEXF_POINT);
    C.r_Sampler("jitter3", JITTER(3), true, D3DTADDRESS_WRAP, D3DTEXF_POINT, D3DTEXF_NONE, D3DTEXF_POINT);
}
} // namespace xray::render::RENDER_NAMESPACE
#endif
