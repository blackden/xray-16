add_library(xrAPI)

target_sources(xrAPI PRIVATE
    stdafx.h
    stdafx.cpp
    xrAPI.cpp
)

target_include_directories(xrAPI
    PRIVATE
    "${XRAY_SOURCE_DIR}/src"
)

target_link_libraries(xrAPI
    PRIVATE
    xrCore
)

set_target_properties(xrAPI PROPERTIES
    PREFIX ""
)

target_precompile_headers(xrAPI
    PRIVATE
    stdafx.h
)
