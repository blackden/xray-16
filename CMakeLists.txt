cmake_minimum_required(VERSION 3.23)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(PreProjectInit)

calculate_xray_build_id(XRAY_BUILD_ID)
project(OpenXRay
    DESCRIPTION "OpenXRay is an improved version of the X-Ray Engine, \
                the game engine used in the world-famous S.T.A.L.K.E.R. game series by GSC Game World."
    VERSION 1.6.02.${XRAY_BUILD_ID}
    HOMEPAGE_URL "https://github.com/OpenXRay/xray-16"
    LANGUAGES CXX C
)

# Keep a stable engine root when OpenXRay is embedded with add_subdirectory().
# CMAKE_SOURCE_DIR belongs to the outer application in that configuration.
set(XRAY_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")

# Static single-binary rule (ADR 0004): every internal module is a STATIC library linked into xr_3da.
set(BUILD_SHARED_LIBS OFF CACHE BOOL "Build shared libraries" FORCE)

option(XRAY_USE_LUAJIT   "Use LuaJIT"                 ON)
option(XRAY_USE_ASAN     "Use AddressSanitizer"       OFF)
option(XRAY_ENABLE_TRACY "Enable tracy profiler"      OFF)

# Fork version shown by L2 `devtools` (main menu corner, logs; #183): "<XRAY_FORK_VERSION> (<sha7>, build <id>)".
set(XRAY_FORK_VERSION "1.6.02.dev" CACHE STRING "OpenXRay fork version string (devtools BuildInfo)")

include(XRay.Build)
include(XRay.Packaging)

add_subdirectory(Externals)
add_subdirectory(src)
add_subdirectory(res)
add_subdirectory(misc)

# L0 CTest suite (M2.3 #25). enable_testing() must stay in this top-level scope so the build root
# gets the CTestTestfile that `ctest --test-dir build/<preset>` (xr-dev test) reads.
option(BUILD_TESTING "Build the L0 CTest suite (tests/)" ON)
if (BUILD_TESTING)
    enable_testing()
    add_subdirectory(tests)
endif()
