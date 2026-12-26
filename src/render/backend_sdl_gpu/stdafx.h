#pragma once

// L2 `render` / backend_sdl_gpu precompiled header (M5.A-7 #103, ADR-0006).
// L0 + L1 (SDL3) + render contracts only: zero OpenGL/glad headers, zero L3/L4 or peer-L2 headers.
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
#include <SDL3/SDL_gpu.h>
#include <imgui.h>

#include "render/vis_common.h"
#include "Include/xrRender/IRender.h"
#include "Include/xrRender/IRenderable.h"
#include "Include/xrRender/DeviceFlags.h"
#include "Include/xrRender/ShadersExternalData.h"

#include "xrParticles/psystem.h"

#include "RenderHost.h"
#include "render/RenderDebug.hpp"

#define R_GL 0
#define R_R1 1
#define R_R2 2
#define R_R3 3
#define R_R4 4
#define RENDER R_GL

#include "SdlGpuCommonTypes.h"

#include "SdlGpuHW.h"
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
