add_library(xrMaterialSystem)

target_sources_grouped(
    TARGET xrMaterialSystem
    NAME "Kernel"
    FILES
    GameMtlLib.cpp
    GameMtlLib.h
    GameMtlLib_Engine.cpp
)

target_include_directories(xrMaterialSystem
    PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${XRAY_SOURCE_DIR}/src"
)

target_link_libraries(xrMaterialSystem
    PUBLIC
    xrMiscMath

    PRIVATE
    xrAPI
    xrCore
)

set_target_properties(xrMaterialSystem PROPERTIES
    PREFIX ""
)

target_precompile_headers(xrMaterialSystem
    PRIVATE
    stdafx.h
)
