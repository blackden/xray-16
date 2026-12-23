#pragma once

#pragma warning(disable : 4995)
#include "xrEngine/stdafx.h"
#pragma warning(default : 4995)
#pragma warning(disable : 4714)
#pragma warning(4 : 4018)
#pragma warning(4 : 4244)
#pragma warning(disable : 4237)

#include "render/vis_common.h"
#include "xrEngine/Render.h"
#include "xrEngine/IGame_Level.h"

#include "xrParticles/psystem.h"

#include "glad/gl.h"
#include <SDL3/SDL_opengl.h>
#include <SDL3/SDL_opengl_glext.h>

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
