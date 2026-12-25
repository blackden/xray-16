# L2 `render` / backend_null (M3.3 #35, M5.0 #80): headless IRenderBackend + `renderer_null`
# module and legacy no-op render services + .ogf/.omf kinematics for headless QA.
# Strict hygiene: L0 + xrRenderFrontend only; no GL/SDL/ImGui, no xrEngine/xrAPI/GEnv,
# no root src/.
add_library(xrRenderNull STATIC)

target_sources(xrRenderNull PRIVATE
    ../include/render/RenderBackendNull.hpp
    src/NullRendererModule.cpp
    src/NullServices.hpp
    src/NullServices.cpp
    src/NullVisuals.hpp
    src/NullVisuals.cpp
    src/RenderBackendNull.cpp
)

target_include_directories(xrRenderNull
    PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_link_libraries(xrRenderNull
    PUBLIC
    xrRenderFrontend

    PRIVATE
    xrVfs
    xrCDB
    xrMaterialSystem
)

target_compile_features(xrRenderNull PUBLIC cxx_std_20)

target_compile_options(xrRenderNull PRIVATE -Wall -Wextra -Werror)

set_target_properties(xrRenderNull PROPERTIES
    PREFIX ""
)
