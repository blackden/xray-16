#include "stdafx.h"
#pragma hdrstop

#include "SH_Atomic.h"
#include "ResourceManager.h"

namespace xray::render::RENDER_NAMESPACE
{
// Atomic
// SVS::~SVS()
//{
//    _RELEASE(vs);
//    dxRenderDeviceRender::Instance().Resources->_DeleteVS(this);
//}
// SPS::~SPS()
//{
//     _RELEASE(ps);
//     dxRenderDeviceRender::Instance().Resources->_DeletePS(this);
//}
// SState::~SState()
//{
//    _RELEASE(state);
//    dxRenderDeviceRender::Instance().Resources->_DeleteState(this);
//}
// SDeclaration::~SDeclaration()
//{
//    _RELEASE(dcl);
//    dxRenderDeviceRender::Instance().Resources->_DeleteDecl(this);
//}

///////////////////////////////////////////////////////////////////////
//  SVS
SVS::SVS() : sh(0) {}

SVS::~SVS()
{
    if (RImplementation.Resources)
        RImplementation.Resources->_DeleteVS(this);

#if defined(USE_OGL)
    if (GLAD_GL_ARB_separate_shader_objects)
        CHK_GL(glDeleteProgram(sh));
    else
        CHK_GL(glDeleteShader(sh));
#elif defined(USE_SDL_GPU)
    if (sh && HW.GetGpuDevice())
        SDL_ReleaseGPUShader(HW.GetGpuDevice(), sh);
#else
#error No graphics API selected or enabled!
#endif
}

///////////////////////////////////////////////////////////////////////
// SPS
SPS::~SPS()
{
#if defined(USE_OGL)
    if (GLAD_GL_ARB_separate_shader_objects)
        CHK_GL(glDeleteProgram(sh));
    else
        CHK_GL(glDeleteShader(sh));
#elif defined(USE_SDL_GPU)
    if (sh && HW.GetGpuDevice())
        SDL_ReleaseGPUShader(HW.GetGpuDevice(), sh);
#else
#error No graphics API selected or enabled!
#endif

    if (RImplementation.Resources)
        RImplementation.Resources->_DeletePS(this);
}

///////////////////////////////////////////////////////////////////////
// SGS
SGS::~SGS()
{
#if defined(USE_OGL)
    if (GLAD_GL_ARB_separate_shader_objects)
        CHK_GL(glDeleteProgram(sh));
    else
        CHK_GL(glDeleteShader(sh));
#elif defined(USE_SDL_GPU)
    if (sh && HW.GetGpuDevice())
        SDL_ReleaseGPUShader(HW.GetGpuDevice(), sh);
#else
#error No graphics API selected or enabled!
#endif

    if (RImplementation.Resources)
        RImplementation.Resources->_DeleteGS(this);
}

SHS::~SHS()
{
#if defined(USE_OGL)
    if (GLAD_GL_ARB_separate_shader_objects)
        CHK_GL(glDeleteProgram(sh));
    else
        CHK_GL(glDeleteShader(sh));
#elif defined(USE_SDL_GPU)
    if (sh && HW.GetGpuDevice())
        SDL_ReleaseGPUShader(HW.GetGpuDevice(), sh);
#else
#error No graphics API selected or enabled!
#endif

    if (RImplementation.Resources)
        RImplementation.Resources->_DeleteHS(this);
}

SDS::~SDS()
{
#if defined(USE_OGL)
    if (GLAD_GL_ARB_separate_shader_objects)
        CHK_GL(glDeleteProgram(sh));
    else
        CHK_GL(glDeleteShader(sh));
#elif defined(USE_SDL_GPU)
    if (sh && HW.GetGpuDevice())
        SDL_ReleaseGPUShader(HW.GetGpuDevice(), sh);
#endif

    if (RImplementation.Resources)
        RImplementation.Resources->_DeleteDS(this);
}

SCS::~SCS()
{
#if defined(USE_OGL)
    if (GLAD_GL_ARB_separate_shader_objects)
        CHK_GL(glDeleteProgram(sh));
    else
        CHK_GL(glDeleteShader(sh));
#elif defined(USE_SDL_GPU)
    if (sh && HW.GetGpuDevice())
        SDL_ReleaseGPUShader(HW.GetGpuDevice(), sh);
#else
#error No graphics API selected or enabled!
#endif

    if (RImplementation.Resources)
        RImplementation.Resources->_DeleteCS(this);
}

#if defined(USE_OGL)
SPP::~SPP()
{
    if (GLAD_GL_ARB_separate_shader_objects)
        CHK_GL(glDeleteProgramPipelines(1, &pp));
    else
        CHK_GL(glDeleteProgram(pp));

    if (RImplementation.Resources)
        RImplementation.Resources->_DeletePP(this);
}
#endif // USE_OGL

///////////////////////////////////////////////////////////////////////
//	SState
SState::~SState()
{
    _RELEASE(state);
    if (RImplementation.Resources)
        RImplementation.Resources->_DeleteState(this);
}

///////////////////////////////////////////////////////////////////////
//	SDeclaration
SDeclaration::~SDeclaration()
{
    if (RImplementation.Resources)
        RImplementation.Resources->_DeleteDecl(this);
    //	Release vertex layout
#if defined(USE_OGL)
    glDeleteVertexArrays(1, &dcl);
#elif defined(USE_SDL_GPU)
    gpu_attrs.clear();
#else
#error No graphics API selected or enabled!
#endif
}
} // namespace xray::render::RENDER_NAMESPACE
