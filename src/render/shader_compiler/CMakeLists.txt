# L2 `render` / shader_compiler (M5.A-2 #98, ADR-0006):
# Unified `#version 450` GLSL -> SPIR-V 1.3 + MSL 2.4 compiler, `variants.ltx` resolver,
# `SPIRV-Cross` dense sampler/UBO reflection, and `.xsgc` disk cache.
# Strict hygiene: L0 (`xrCore`, `xrVfs`) + 3P (`glslang`, `SPIRV-Cross`) only;
# no L1/L3/L4 or peer-L2 includes, no root `src/`.

include(XRay.ShaderCompiler)

add_library(xrShaderCompiler STATIC)

target_sources(xrShaderCompiler PRIVATE
    include/render/shader_compiler/ShaderCompiler.hpp

    src/Sha256.hpp
    src/Sha256.cpp
    src/SpirvPatcher.hpp
    src/SpirvPatcher.cpp
    src/VariantTable.cpp
    src/ShaderCache.cpp
    src/ShaderCompiler.cpp
)

target_include_directories(xrShaderCompiler
    PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"

    PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_link_libraries(xrShaderCompiler
    PRIVATE
    xrCore
    xrVfs
    ${XRAY_SHADER_COMPILER_3P_LIBS}
)

target_compile_features(xrShaderCompiler PUBLIC cxx_std_20)

if (XRAY_SHADER_COMPILER_FETCHED_GLSLANG)
    target_compile_definitions(xrShaderCompiler PRIVATE XRAY_GLSLANG_FETCHED=1)
endif()
if (XRAY_SHADER_COMPILER_FETCHED_SPIRV_CROSS)
    target_compile_definitions(xrShaderCompiler PRIVATE XRAY_SPIRV_CROSS_FETCHED=1)
endif()

target_compile_options(xrShaderCompiler PRIVATE -Wall -Wextra -Werror)

set_target_properties(xrShaderCompiler PROPERTIES
    PREFIX ""
    UNITY_BUILD OFF
)
