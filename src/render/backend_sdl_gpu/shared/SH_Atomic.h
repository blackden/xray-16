#pragma once

#include "xrCore/xr_resource.h"
#include "tss_def.h"

#if defined(USE_OGL)
#include "gl/glState.h"
#elif defined(USE_SDL_GPU)
#include "SdlGpuState.h"
#endif

namespace xray::render::RENDER_NAMESPACE
{
#if !defined(USE_SDL_GPU)
#pragma pack(push, 4)
#endif
//////////////////////////////////////////////////////////////////////////
// Atomic resources
//////////////////////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////////////////////
struct SVS : public xr_resource_named
{
#if defined(USE_OGL)
    GLuint sh;
#elif defined(USE_SDL_GPU)
    SDL_GPUShader* sh{};
#else
#error No graphics API selected or enabled!
#endif
    R_constant_table constants;
    SVS();
    ~SVS();
};
typedef resptr_core<SVS, resptr_base<SVS>> ref_vs;

//////////////////////////////////////////////////////////////////////////
struct SPS : public xr_resource_named
{
#if defined(USE_OGL)
    GLuint sh;
#elif defined(USE_SDL_GPU)
    SDL_GPUShader* sh{};
#else
#error No graphics API selected or enabled!
#endif
    R_constant_table constants;
    ~SPS();
};
typedef resptr_core<SPS, resptr_base<SPS>> ref_ps;

//////////////////////////////////////////////////////////////////////////
struct SGS : public xr_resource_named
{
#if defined(USE_OGL)
    GLuint sh;
#elif defined(USE_SDL_GPU)
    SDL_GPUShader* sh{};
#else
#error No graphics API selected or enabled!
#endif
    R_constant_table constants;
    ~SGS();
};
typedef resptr_core<SGS, resptr_base<SGS>> ref_gs;

struct SHS : public xr_resource_named
{
#if defined(USE_OGL)
    GLuint sh;
#elif defined(USE_SDL_GPU)
    SDL_GPUShader* sh{};
#else
#error No graphics API selected or enabled!
#endif
    R_constant_table constants;
    ~SHS();
};
typedef resptr_core<SHS, resptr_base<SHS>> ref_hs;

struct SDS : public xr_resource_named
{
#if defined(USE_OGL)
    GLuint sh;
#elif defined(USE_SDL_GPU)
    SDL_GPUShader* sh{};
#else
#error No graphics API selected or enabled!
#endif
    R_constant_table constants;
    ~SDS();
};
typedef resptr_core<SDS, resptr_base<SDS>> ref_ds;

struct SCS : public xr_resource_named
{
#if defined(USE_OGL)
    GLuint sh;
#elif defined(USE_SDL_GPU)
    SDL_GPUShader* sh{};
#else
#error No graphics API selected or enabled!
#endif
    R_constant_table constants;
    ~SCS();
};
typedef resptr_core<SCS, resptr_base<SCS>> ref_cs;

#if defined(USE_OGL)
struct SPP : public xr_resource_named
{
    // Program pipeline object
    // or shader program if ARB_separate_shader_objects is unavailabe
    GLuint pp{};
    R_constant_table constants;

    SPP() = default;
    SPP(GLuint _pp) : pp(_pp) {}
    ~SPP();
};
typedef resptr_core<SPP, resptr_base<SPP>> ref_pp;
#endif // USE_OGL

//////////////////////////////////////////////////////////////////////////
struct SState : public xr_resource_flagged
{
    ID3DState* state{};
    SimulatorStates state_code;
    SState() = default;
    ~SState();
};
typedef resptr_core<SState, resptr_base<SState>> ref_state;

//////////////////////////////////////////////////////////////////////////
struct SDeclaration : public xr_resource_flagged
{
#if defined(USE_OGL)
    GLuint dcl;
#elif defined(USE_SDL_GPU)
    xr_vector<SDL_GPUVertexAttribute> gpu_attrs;
#else
#error No graphics API selected or enabled!
#endif

    //	Use this for DirectX10 to cache DX9 declaration for comparison purpose only
    xr_vector<VertexElement> dcl_code;
#if defined(USE_SDL_GPU)
    u32 vertex_stride{};
#endif
    SDeclaration() = default;
    ~SDeclaration();
};
typedef resptr_core<SDeclaration, resptr_base<SDeclaration>> ref_declaration;

#if !defined(USE_SDL_GPU)
#pragma pack(pop)
#endif
} // namespace xray::render::RENDER_NAMESPACE
