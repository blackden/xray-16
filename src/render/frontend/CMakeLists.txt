# L2 `render` / frontend (M3.3 #35, ADR-0003): API-independent render orchestration.
# RenderFrontend (frame tick, scene/env frame data, L3 service sinks), the HOM software
# occlusion rasterizer, the shadow-map allocator and light records. Strict hygiene: L0 +
# xrParticles only; no xrEngine / xrScriptEngine / OpenGL / SDL / ImGui headers, no root src/.
add_library(xrRenderFrontend STATIC)

target_sources(xrRenderFrontend PRIVATE
    # Public contracts (src/render/include)
    ../include/render/IRenderBackend.hpp
    ../include/render/IRenderFrontend.hpp
    ../include/render/RenderBackendNull.hpp
    ../include/render/RendererModule.hpp
    ../include/render/RenderDebug.hpp
    ../include/render/RenderTypes.hpp
    ../include/render/vis_common.h
    ../include/render/vis_object_data.h

    # Frontend headers shared with the backends
    include/render/frontend/occRasterizer.h
    include/render/frontend/R_light.h
    include/render/frontend/SMAP_Allocator.h

    src/pch.hpp
    src/occRasterizer.cpp
    src/occRasterizer_core.cpp
    src/RenderDebug.cpp
    src/RenderFrontend.cpp
    src/RenderFactory.cpp
)

target_include_directories(xrRenderFrontend
    PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/../include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"

    PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_link_libraries(xrRenderFrontend
    PUBLIC
    xrCore
    xrMiscMath
    xrParticles
)

target_compile_features(xrRenderFrontend PUBLIC cxx_std_20)

target_compile_options(xrRenderFrontend PRIVATE -Wall -Wextra -Werror)

set_target_properties(xrRenderFrontend PROPERTIES
    PREFIX ""
)

target_precompile_headers(xrRenderFrontend
    PRIVATE
    src/pch.hpp
)
