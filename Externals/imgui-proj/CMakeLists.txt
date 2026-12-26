# Dear ImGui, split by layer (M3.6 #38):
#   xrImGui       - core only (context, widgets, tables, draw lists, docking / viewports); no GL, no
#                   platform backend. Linked by L2 `devtools` and every ImGui user.
#   xrImGuiSDLGPU - `imgui_impl_sdlgpu3` renderer backend on top of xrImGui; only the SDL_GPU render
#                   backend (`src/render/backend_sdl_gpu`) links it.
add_library(xrImGui STATIC)

set(IMGUI_DIR "${XRAY_SOURCE_DIR}/Externals/imgui")

target_sources(xrImGui PRIVATE
    "${IMGUI_DIR}/imconfig.h"
    "${IMGUI_DIR}/imgui.cpp"
    "${IMGUI_DIR}/imgui.h"
    "${IMGUI_DIR}/imgui_demo.cpp"
    "${IMGUI_DIR}/imgui_draw.cpp"
    "${IMGUI_DIR}/imgui_tables.cpp"
    "${IMGUI_DIR}/imgui_widgets.cpp"
    "${IMGUI_DIR}/imgui_internal.h"
    "${IMGUI_DIR}/imstb_rectpack.h"
    "${IMGUI_DIR}/imstb_textedit.h"
    "${IMGUI_DIR}/imstb_truetype.h"
)

target_include_directories(xrImGui
    PUBLIC
    "${IMGUI_DIR}"
)

target_compile_definitions(xrImGui
    PUBLIC
    IMGUI_DISABLE_OBSOLETE_KEYIO
    IMGUI_DISABLE_OBSOLETE_FUNCTIONS
    IMGUI_DEFINE_MATH_OPERATORS

    PRIVATE
    IMGUI_EXPORTS
)

set_target_properties(xrImGui PROPERTIES
    PREFIX ""
    POSITION_INDEPENDENT_CODE ${BUILD_SHARED_LIBS}
)

add_library(xrImGuiSDLGPU STATIC)

target_sources(xrImGuiSDLGPU PRIVATE
    "${IMGUI_DIR}/backends/imgui_impl_sdlgpu3.cpp"
    "${IMGUI_DIR}/backends/imgui_impl_sdlgpu3.h"
    "${IMGUI_DIR}/backends/imgui_impl_sdlgpu3_shaders.h"
)

target_link_libraries(xrImGuiSDLGPU
    PUBLIC
    xrImGui

    PRIVATE
    SDL3::SDL3
)

target_compile_definitions(xrImGuiSDLGPU
    PRIVATE
    IMGUI_EXPORTS
)

set_target_properties(xrImGuiSDLGPU PROPERTIES
    PREFIX ""
    POSITION_INDEPENDENT_CODE ${BUILD_SHARED_LIBS}
)
