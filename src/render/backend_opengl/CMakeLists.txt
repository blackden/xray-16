include("${CMAKE_CURRENT_SOURCE_DIR}/../r_shared.cmake")

add_library(xrRender_GL)

target_sources(xrRender_GL PRIVATE
    ${XR_RENDER_SHARED_SOURCES}
    gl_rendertarget_build_textures.cpp
    gl_rendertarget_phase_flip.cpp
    gl_rendertarget_u_set_rt.cpp
    r2_test_hw.cpp
    rgl_shaders.cpp
    stdafx.cpp
    stdafx.h
    RenderBackendGL.cpp
    xrRender_GL.cpp
    # ODR hazard: defines xray::render::occRasterizer::{on_dbg_render, test} outside
    # RENDER_NAMESPACE, so keep compiled in xrRender_GL only (M5.A-5 #101).
    shared/occRasterizer_debug.cpp
    gl/Blender_Recorder_GL.cpp
    gl/CommonTypes.h
    gl/glBufferUtils.cpp
    gl/glDetailManager_VS.cpp
    gl/glHWCaps.cpp
    gl/glHW.cpp
    gl/glHW.h
    gl/glR_Backend_Runtime.h
    gl/glr_constants.cpp
    gl/glr_constants_cache.h
    gl/glr_screenshot.cpp
    gl/xrImage_Resampler.cpp
    gl/xrImage_Resampler.h
    gl/glResourceManager_Resources.cpp
    gl/glResourceManager_Scripting.cpp
    gl/glSH_RT.cpp
    gl/glSH_Texture.cpp
    gl/glShaderCensus.cpp
    gl/glShaderCensus.h
    gl/glState.cpp
    gl/glState.h
    gl/glStateUtils.cpp
    gl/glStateUtils.h
    gl/glTexture.cpp
    gl/glTextureUtils.cpp
    gl/glTextureUtils.h
    ../../../sdk/include/glad/gl.c
    ../../../sdk/include/glad/gl.h
    ../../../sdk/include/KHR/khrplatform.h
)

# L2 `render` / backend_opengl (M3.3 #35, isolated in M3.4 #36): OpenGL 4.1 Core backend.
# L0 + render contracts only: the L3 engine is reached through IRenderEngineHost
# (render/RenderEngineHost.hpp), bound by L3 via RendererModule::BindEngineHost(); shader scripts
# run on an L3-owned Lua state (IShaderScriptRegistrar), bound here with luabind directly.
target_include_directories(xrRender_GL
    PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/shared"
    "${CMAKE_CURRENT_SOURCE_DIR}/deferred"
    "${CMAKE_CURRENT_SOURCE_DIR}/gl"
    "${CMAKE_CURRENT_SOURCE_DIR}/../include/Include/xrRender"
    "${XRAY_SOURCE_DIR}/sdk/include" # glad (gl.c is compiled here, PRIVATE to the backend)
    "${XRAY_SOURCE_DIR}/sdk/include/DirectXMesh" # FlexibleVertexFormat.h (D3DFVF_* decoding)
    "${XRAY_SOURCE_DIR}/Externals"
)

# Third-party headers: their own warnings must not trip -Werror below.
target_include_directories(xrRender_GL
    SYSTEM PRIVATE
    "${XRAY_SOURCE_DIR}/Externals/gli"
    "${XRAY_SOURCE_DIR}/Externals/gli/external"
)

target_link_libraries(xrRender_GL
    PUBLIC
    xrRenderFrontend

    PRIVATE
    xrCDB
    xrCore
    xrVfs
    xrMaterialSystem
    xrParticles
    xrPlatform # L1: pure window rules (DisplayMath.hpp), DefaultBackend()
    xrLuabind
    xrImGuiGL # ImGui core + imgui_impl_opengl3 (dxImGuiRender.cpp), M3.6 #38
    SDL3::SDL3
)

target_compile_features(xrRender_GL PUBLIC cxx_std_20)

target_compile_options(xrRender_GL PRIVATE -Wall -Wextra -Werror)

# Vendored glad loader (third-party C): silence its warnings only. Source-file options come
# after target options on the command line, so `-w` here leaves -Wall -Wextra -Werror in force
# for every C++ TU of xrRender_GL. Apple Clang flags gl.c with -Wcast-function-type-mismatch.
set_source_files_properties("${XRAY_SOURCE_DIR}/sdk/include/glad/gl.c"
    PROPERTIES COMPILE_OPTIONS "-w"
)

target_compile_definitions(xrRender_GL
    PRIVATE
    USE_OGL
    RENDER_NAMESPACE=render_gl
    PURE_DYNAMIC_CAST
)

set_target_properties(xrRender_GL PROPERTIES
    PREFIX ""
)

target_precompile_headers(xrRender_GL
    PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:stdafx.h>
)
