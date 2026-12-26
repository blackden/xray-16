add_library(xrLzokay STATIC
    lzokay.cpp
    lzokay.hpp
)

target_include_directories(xrLzokay
    PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_compile_features(xrLzokay PUBLIC cxx_std_17)
target_compile_options(xrLzokay PRIVATE -w)

set_target_properties(xrLzokay PROPERTIES
    PREFIX ""
    UNITY_BUILD OFF
)
