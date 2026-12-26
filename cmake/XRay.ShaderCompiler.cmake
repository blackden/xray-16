include_guard(GLOBAL)

# `xrShaderCompiler` third-party dependencies (M5.A-2 #98, ADR-0006):
# glslang 15.1.0 + SPIRV-Cross vulkan-sdk-1.4.304.0.
# Tries system packages first (`find_package`); falls back to pinned static FetchContent builds.
# Third-party targets get `-w` and `SYSTEM` include dirs so OpenXRay compiles cleanly with
# C++20 and `-Wall -Wextra -Werror`.

set(XRAY_GLSLANG_VERSION "15.1.0")
set(XRAY_SPIRV_CROSS_TAG "vulkan-sdk-1.4.304.0")
option(XRAY_SHADER_COMPILER_FORCE_FETCH "Always build pinned glslang and SPIRV-Cross instead of system packages" OFF)

function(_xray_isolate_3p_target target_name)
    if (NOT TARGET "${target_name}")
        return()
    endif()
    get_target_property(_aliased "${target_name}" ALIASED_TARGET)
    if (_aliased)
        set(_real "${_aliased}")
    else()
        set(_real "${target_name}")
    endif()
    get_target_property(_imported "${_real}" IMPORTED)
    if (_imported)
        return()
    endif()
    get_target_property(_type "${_real}" TYPE)
    if (NOT _type STREQUAL "INTERFACE_LIBRARY")
        target_compile_options("${_real}" PRIVATE -w)
        set_target_properties("${_real}" PROPERTIES UNITY_BUILD OFF)
    endif()
    get_target_property(_inc "${_real}" INTERFACE_INCLUDE_DIRECTORIES)
    if (_inc)
        set_property(TARGET "${_real}" APPEND PROPERTY INTERFACE_SYSTEM_INCLUDE_DIRECTORIES "${_inc}")
    endif()
endfunction()

set(_xray_have_glslang OFF)
set(_xray_have_spirv_cross OFF)

if (NOT XRAY_SHADER_COMPILER_FORCE_FETCH)
    find_package(glslang QUIET CONFIG)
    if (TARGET glslang::glslang AND TARGET glslang::SPIRV AND TARGET glslang::glslang-default-resource-limits)
        set(_xray_have_glslang ON)
    endif()

    find_package(SPIRV-Cross QUIET CONFIG)
    if (NOT (TARGET spirv-cross-core AND TARGET spirv-cross-glsl AND TARGET spirv-cross-msl))
        find_package(spirv_cross_core QUIET CONFIG)
        find_package(spirv_cross_glsl QUIET CONFIG)
        find_package(spirv_cross_msl QUIET CONFIG)
    endif()
    if (TARGET spirv-cross-core AND TARGET spirv-cross-glsl AND TARGET spirv-cross-msl)
        set(_xray_have_spirv_cross ON)
    endif()
endif()

set(_xray_sc_fetch_args "")
if (CMAKE_VERSION VERSION_GREATER_EQUAL 3.25)
    list(APPEND _xray_sc_fetch_args SYSTEM)
endif()
if (CMAKE_VERSION VERSION_GREATER_EQUAL 3.28)
    list(APPEND _xray_sc_fetch_args EXCLUDE_FROM_ALL)
endif()

if (NOT _xray_have_glslang)
    include(FetchContent)
    message(STATUS "glslang: system package not found, fetching pinned ${XRAY_GLSLANG_VERSION}")

    set(ENABLE_GLSLANG_BINARIES OFF CACHE BOOL "" FORCE)
    set(ENABLE_CTEST OFF CACHE BOOL "" FORCE)
    set(GLSLANG_TESTS OFF CACHE BOOL "" FORCE)
    set(GLSLANG_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
    set(BUILD_EXTERNAL OFF CACHE BOOL "" FORCE)
    set(ENABLE_OPT OFF CACHE BOOL "" FORCE)
    set(ENABLE_HLSL OFF CACHE BOOL "" FORCE)
    set(ENABLE_SPVREMAPPER OFF CACHE BOOL "" FORCE)
    set(ALLOW_EXTERNAL_SPIRV_TOOLS OFF CACHE BOOL "" FORCE)
    set(ENABLE_EXCEPTIONS ON CACHE BOOL "" FORCE)
    set(ENABLE_RTTI ON CACHE BOOL "" FORCE)
    set(ENABLE_PCH OFF CACHE BOOL "" FORCE)

    FetchContent_Declare(glslang
        URL "https://github.com/KhronosGroup/glslang/archive/refs/tags/${XRAY_GLSLANG_VERSION}.tar.gz"
        URL_HASH SHA256=4bdcd8cdb330313f0d4deed7be527b0ac1c115ff272e492853a6e98add61b4bc
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        ${_xray_sc_fetch_args}
    )
    FetchContent_MakeAvailable(glslang)

    foreach(_t IN ITEMS
        glslang
        MachineIndependent
        GenericCodeGen
        OSDependent
        SPIRV
        glslang-default-resource-limits
    )
        _xray_isolate_3p_target("${_t}")
    endforeach()
    set(XRAY_GLSLANG_SOURCE "fetched ${XRAY_GLSLANG_VERSION}")
    set(XRAY_SHADER_COMPILER_FETCHED_GLSLANG ON)
else()
    _xray_isolate_3p_target(glslang::glslang)
    _xray_isolate_3p_target(glslang::SPIRV)
    _xray_isolate_3p_target(glslang::glslang-default-resource-limits)
    set(XRAY_GLSLANG_SOURCE "system")
    set(XRAY_SHADER_COMPILER_FETCHED_GLSLANG OFF)
endif()

if (NOT _xray_have_spirv_cross)
    include(FetchContent)
    message(STATUS "SPIRV-Cross: system package not found, fetching pinned ${XRAY_SPIRV_CROSS_TAG}")

    set(SPIRV_CROSS_STATIC ON CACHE BOOL "" FORCE)
    set(SPIRV_CROSS_SHARED OFF CACHE BOOL "" FORCE)
    set(SPIRV_CROSS_CLI OFF CACHE BOOL "" FORCE)
    set(SPIRV_CROSS_ENABLE_TESTS OFF CACHE BOOL "" FORCE)
    set(SPIRV_CROSS_ENABLE_GLSL ON CACHE BOOL "" FORCE)
    set(SPIRV_CROSS_ENABLE_MSL ON CACHE BOOL "" FORCE)
    set(SPIRV_CROSS_ENABLE_HLSL OFF CACHE BOOL "" FORCE)
    set(SPIRV_CROSS_ENABLE_CPP OFF CACHE BOOL "" FORCE)
    set(SPIRV_CROSS_ENABLE_REFLECT OFF CACHE BOOL "" FORCE)
    set(SPIRV_CROSS_ENABLE_C_API OFF CACHE BOOL "" FORCE)
    set(SPIRV_CROSS_ENABLE_UTIL OFF CACHE BOOL "" FORCE)
    set(SPIRV_CROSS_SKIP_INSTALL ON CACHE BOOL "" FORCE)
    set(SPIRV_CROSS_WERROR OFF CACHE BOOL "" FORCE)

    FetchContent_Declare(SPIRV-Cross
        URL "https://github.com/KhronosGroup/SPIRV-Cross/archive/refs/tags/${XRAY_SPIRV_CROSS_TAG}.tar.gz"
        URL_HASH SHA256=635b9b9ed2318df5ac65a0e1db1f92deb1e9c29e9dac30cd4b14eb3d72be5cf3
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        ${_xray_sc_fetch_args}
    )
    FetchContent_MakeAvailable(SPIRV-Cross)

    foreach(_t IN ITEMS spirv-cross-core spirv-cross-glsl spirv-cross-msl)
        _xray_isolate_3p_target("${_t}")
    endforeach()
    set(XRAY_SPIRV_CROSS_SOURCE "fetched ${XRAY_SPIRV_CROSS_TAG}")
    set(XRAY_SHADER_COMPILER_FETCHED_SPIRV_CROSS ON)
else()
    foreach(_t IN ITEMS spirv-cross-core spirv-cross-glsl spirv-cross-msl)
        _xray_isolate_3p_target("${_t}")
    endforeach()
    set(XRAY_SPIRV_CROSS_SOURCE "system")
    set(XRAY_SHADER_COMPILER_FETCHED_SPIRV_CROSS OFF)
endif()

set(XRAY_SHADER_COMPILER_3P_LIBS
    glslang::glslang
    glslang::SPIRV
    glslang::glslang-default-resource-limits
    spirv-cross-core
    spirv-cross-glsl
    spirv-cross-msl
)

message(STATUS "glslang source:        ${XRAY_GLSLANG_SOURCE}")
message(STATUS "SPIRV-Cross source:    ${XRAY_SPIRV_CROSS_SOURCE}")
