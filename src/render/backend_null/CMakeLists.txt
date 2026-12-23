# L2 `render` / backend_null (M3.3 #35): headless IRenderBackend + `renderer_null` module for
# forge/hal9000/CI smoke tests. Strict hygiene: no GL/SDL/shader files, no xrEngine/xrAPI/GEnv,
# no root src/.
add_library(xrRenderNull STATIC)

target_sources(xrRenderNull PRIVATE
    ../include/render/RenderBackendNull.hpp
    src/RenderBackendNull.cpp
)

target_include_directories(xrRenderNull
    PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_link_libraries(xrRenderNull
    PUBLIC
    xrRenderFrontend
)

target_compile_features(xrRenderNull PUBLIC cxx_std_20)

target_compile_options(xrRenderNull PRIVATE -Wall -Wextra -Werror)

set_target_properties(xrRenderNull PROPERTIES
    PREFIX ""
)
