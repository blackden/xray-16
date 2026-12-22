add_library(xrMaterialSystem STATIC)

target_sources_grouped(
    TARGET xrMaterialSystem
    NAME "Kernel"
    FILES
    include/materials/GameMtlLib.h
    src/GameMtlLib.cpp
)

target_sources_grouped(
    TARGET xrMaterialSystem
    NAME "PCH"
    FILES
    src/stdafx.cpp
    src/stdafx.h
)

target_include_directories(xrMaterialSystem
    PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"

    PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_link_libraries(xrMaterialSystem
    PUBLIC
    xrMiscMath

    PRIVATE
    xrCore
)

target_compile_features(xrMaterialSystem PUBLIC cxx_std_20)

target_compile_options(xrMaterialSystem PRIVATE -Wall -Wextra -Werror)

set_target_properties(xrMaterialSystem PROPERTIES
    PREFIX ""
)

target_precompile_headers(xrMaterialSystem
    PRIVATE
    src/stdafx.h
)
