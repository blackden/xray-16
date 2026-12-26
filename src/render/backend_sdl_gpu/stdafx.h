#pragma once

// L2 `render` / backend_sdl_gpu precompiled header (M5.A-6 #102, ADR-0006).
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

#include "render/vis_common.h"
#include "Include/xrRender/IRender.h"
#include "Include/xrRender/IRenderable.h"
#include "Include/xrRender/DeviceFlags.h"
#include "Include/xrRender/ShadersExternalData.h"

#include "xrParticles/psystem.h"

#include "render/RenderDebug.hpp"
#include "render/RenderEngineHost.hpp"
#include "Common/_d3d_extensions.h"

#define R_GL 0
#define R_R1 1
#define R_R2 2
#define R_R3 3
#define R_R4 4
#define RENDER R_GL

#include "SdlGpuCommonTypes.h"
#include "SdlGpuHW.h"
