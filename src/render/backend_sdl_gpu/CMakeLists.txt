# L2 `render` / backend_sdl_gpu (M5.A-7 #103, ADR-0006):
# Full CoP R2/R3 deferred renderer wired onto native SDL_GPU (`renderer_sdl_gpu`).
# Strict 5-layer DAG: L0 + L1 (xrPlatform, SDL3) + L2 render contracts
# (xrRenderFrontend, xrShaderCompiler, xrParticles, xrLuabind, xrImGuiSDLGPU).
# Zero OpenGL/glad headers, zero L3/L4 or peer-L2 includes.

include("${CMAKE_CURRENT_SOURCE_DIR}/../r_shared.cmake")

add_library(xrRender_SDLGPU STATIC)

target_sources(xrRender_SDLGPU PRIVATE
    ${XR_RENDER_SHARED_SOURCES}

    include/render/backend_sdl_gpu/SdlGpuBackend.hpp
    include/render/backend_sdl_gpu/SdlGpuCommandTape.hpp
    include/render/backend_sdl_gpu/SdlGpuDevice.hpp
    include/render/backend_sdl_gpu/SdlGpuPsoCache.hpp
    include/render/backend_sdl_gpu/SdlGpuShaderCache.hpp

    SdlGpuCommonTypes.h
    SdlGpuConstantsCache.h
    SdlGpuHW.h
    SdlGpuR_Backend_Runtime.h
    SdlGpuShaderCensus.hpp
    SdlGpuState.h
    SdlGpuTextureUtils.hpp
    stdafx.cpp
    stdafx.h

    RenderBackendSdlGpu.cpp
    SdlGpuBlenderRecorder.cpp
    SdlGpuBufferUtils.cpp
    SdlGpuCommandTape.cpp
    SdlGpuConstants.cpp
    SdlGpuDetailManager_VS.cpp
    SdlGpuHW.cpp
    SdlGpuHWCaps.cpp
    SdlGpuPsoCache.cpp
    SdlGpuR_Backend_Runtime.cpp
    SdlGpuRenderTarget.cpp
    SdlGpuRendererModule.cpp
    SdlGpuResourceManager_Resources.cpp
    SdlGpuResourceManager_Scripting.cpp
    SdlGpuSH_RT.cpp
    SdlGpuSH_Texture.cpp
    SdlGpuScreenshot.cpp
    SdlGpuShaderCache.cpp
    SdlGpuShaderCensus.cpp
    SdlGpuShaders.cpp
    SdlGpuState.cpp
    SdlGpuTexture.cpp
    SdlGpuTextureUtils.cpp
)

target_include_directories(xrRender_SDLGPU
    PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"

    PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/../backend_opengl"
    "${CMAKE_CURRENT_SOURCE_DIR}/../backend_opengl/shared"
    "${CMAKE_CURRENT_SOURCE_DIR}/../backend_opengl/deferred"
    "${CMAKE_CURRENT_SOURCE_DIR}/../include/Include/xrRender"
    "${XRAY_SOURCE_DIR}/sdk/include/DirectXMesh"
    "${XRAY_SOURCE_DIR}/Externals"
)

target_include_directories(xrRender_SDLGPU
    SYSTEM PRIVATE
    "${XRAY_SOURCE_DIR}/Externals/gli"
    "${XRAY_SOURCE_DIR}/Externals/gli/external"
)

target_link_libraries(xrRender_SDLGPU
    PUBLIC
    xrRenderFrontend

    PRIVATE
    xrShaderCompiler
    xrCore
    xrVfs
    xrMiscMath
    xrCDB
    xrMaterialSystem
    xrParticles
    xrPlatform
    xrLuabind
    xrImGuiSDLGPU
    SDL3::SDL3
)

target_compile_features(xrRender_SDLGPU PUBLIC cxx_std_20)

target_compile_options(xrRender_SDLGPU PRIVATE -Wall -Wextra -Werror)

target_compile_definitions(xrRender_SDLGPU
    PRIVATE
    USE_SDL_GPU
    GLM_FORCE_DEPTH_ZERO_TO_ONE
    RENDER_NAMESPACE=render_sdlgpu
    PURE_DYNAMIC_CAST
)

set_target_properties(xrRender_SDLGPU PROPERTIES
    PREFIX ""
)

target_precompile_headers(xrRender_SDLGPU
    PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:stdafx.h>
)
