# L2 `render` / particles (M3.3 #35): pure particle simulation (PAPI). Depends ONLY on L0
# (xrCore, xrVfs, xrMiscMath); no xrEngine, no root src/ include.
add_library(xrParticles STATIC)

target_sources_grouped(
    TARGET xrParticles
    NAME "Kernel"
    FILES
    include/xrParticles/psystem.h
    src/stdafx.h
    src/stdafx.cpp
)

target_sources_grouped(
    TARGET xrParticles
    NAME "ParticleAPI"
    FILES
    include/xrParticles/noise.h
    include/xrParticles/particle_actions.h
    include/xrParticles/particle_actions_collection.h
    include/xrParticles/particle_core.h
    include/xrParticles/particle_effect.h
    include/xrParticles/particle_manager.h
    src/noise.cpp
    src/particle_actions.cpp
    src/particle_actions_collection.cpp
    src/particle_actions_collection_io.cpp
    src/particle_core.cpp
    src/particle_effect.cpp
    src/particle_manager.cpp
)

target_include_directories(xrParticles
    PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"

    PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include/xrParticles"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${XRAY_SOURCE_DIR}/Externals/sse2neon" # ARM64 only
)

target_link_libraries(xrParticles
    PUBLIC
    xrCore
    xrVfs
    xrMiscMath
)

target_compile_features(xrParticles PUBLIC cxx_std_20)

target_compile_options(xrParticles PRIVATE -Wall -Wextra -Werror)

set_target_properties(xrParticles PROPERTIES
    PREFIX ""
)

target_precompile_headers(xrParticles
    PRIVATE
    src/stdafx.h
)
