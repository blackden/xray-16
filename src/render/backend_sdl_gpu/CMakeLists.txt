# L2 `render` / backend_sdl_gpu (M5.A-6 #102, ADR-0006):
# Native SDL_GPU backend (`renderer_sdl_gpu`) compiling #version 450 shaders via xrShaderCompiler
# to SPIR-V 1.3 (Vulkan) and MSL 2.4 (Metal). Strict 5-layer DAG: L0 + L1 (xrPlatform, SDL3) +
# L2 render contracts (xrRenderFrontend, xrShaderCompiler, xrParticles) only.

add_library(xrRender_SDLGPU STATIC)

target_sources(xrRender_SDLGPU PRIVATE
    include/render/backend_sdl_gpu/SdlGpuBackend.hpp
    include/render/backend_sdl_gpu/SdlGpuDevice.hpp
    include/render/backend_sdl_gpu/SdlGpuPsoCache.hpp
    include/render/backend_sdl_gpu/SdlGpuShaderCache.hpp

    SdlGpuCommonTypes.h
    SdlGpuHW.h
    stdafx.cpp
    stdafx.h

    RenderBackendSdlGpu.cpp
    SdlGpuHW.cpp
    SdlGpuPsoCache.cpp
    SdlGpuRendererModule.cpp
    SdlGpuShaderCache.cpp
)

target_include_directories(xrRender_SDLGPU
    PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"

    PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/../include/Include/xrRender"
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
    xrPlatform
    SDL3::SDL3
)

target_compile_features(xrRender_SDLGPU PUBLIC cxx_std_20)

target_compile_options(xrRender_SDLGPU PRIVATE -Wall -Wextra -Werror)

target_compile_definitions(xrRender_SDLGPU
    PRIVATE
    USE_SDL_GPU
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
