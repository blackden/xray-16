# L2 `devtools` (M3.6 #38): ImGui developer-tools service + archive tools.
#   xrDevTools        - IDevTools (Hidden / Full / Light, tool registry, ImGui platform layer over
#                       IDevToolsHost), panels (RendererPlayground, WeatherGatePanel, ALifeInspector),
#                       DBG_TRACE, BuildInfo (XRAY_FORK_VERSION). Engine data only through injected
#                       interfaces: no xrEngine / render / xrGame / SDL. Links L0 + xrImGui (core,
#                       no GL backend) + the L1 platform headers.
#   xrDevToolsArchive - `.db` / `.xdb` writer, reader, folder diff (std::filesystem + LZO), shared
#                       by xrCompress, xrUnpack and tests/devtools.
#   xrCompress, xrUnpack - command line tools over xrDevToolsArchive.
# Every include is module-relative (`devtools/...`, `core/...`, `platform/...`): no `src/` root.

add_library(xrDevTools STATIC)

target_sources(xrDevTools PRIVATE
    # Public contracts
    include/devtools/BuildInfo.hpp
    include/devtools/DbgTrace.hpp
    include/devtools/DevPanels.hpp
    include/devtools/IALifeDebugDataSource.hpp
    include/devtools/IDevTools.hpp
    include/devtools/IDevToolsHost.hpp
    include/devtools/IRendererDebugHost.hpp
    include/devtools/IWeatherDebugSource.hpp
    include/devtools/ImGuiHelpers.hpp

    # Implementation
    src/ALifeInspector.cpp
    src/BuildInfo.cpp
    src/DbgTrace.cpp
    src/DevToolsService.cpp
    src/ImGuiHelpers.cpp
    src/RendererPlayground.cpp
    src/WeatherGatePanel.cpp
)

target_include_directories(xrDevTools
    PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"

    PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_link_libraries(xrDevTools
    PUBLIC
    xrCore          # also carries the Tracy public headers (DBG_ZONE)
    xrVfs
    xrMiscMath
    xrImGui         # ImGui core only; imgui_impl_opengl3 lives in xrImGuiGL (render backend)
    # L1 `platform` interfaces (IWindow / IInput / InputCodes) only: no link to the SDL backend.
    xrPlatformHeaders
)

target_compile_features(xrDevTools PUBLIC cxx_std_20)

target_compile_options(xrDevTools PRIVATE -Wall -Wextra -Werror)

target_compile_definitions(xrDevTools
    PRIVATE
    XRAY_FORK_VERSION="${XRAY_FORK_VERSION}"
)

set_target_properties(xrDevTools PROPERTIES
    PREFIX ""
    UNITY_BUILD OFF
)

# --- archive library ---------------------------------------------------------------------------

add_library(xrDevToolsArchive STATIC)

target_sources(xrDevToolsArchive PRIVATE
    tools/archive/include/devtools/tools/Archive.hpp
    tools/archive/src/Archive.cpp
)

target_include_directories(xrDevToolsArchive
    PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/tools/archive/include"
)

target_link_libraries(xrDevToolsArchive
    PRIVATE
    xrCore   # crc32, _compressLZ / _decompressLZ (file table), xr_free
    LZO::LZO # payloads (FindLZO.cmake, found by XRay.Compiler.GNULike.cmake)
)

target_compile_features(xrDevToolsArchive PUBLIC cxx_std_20)

target_compile_options(xrDevToolsArchive PRIVATE -Wall -Wextra -Werror)

set_target_properties(xrDevToolsArchive PROPERTIES
    PREFIX ""
    UNITY_BUILD OFF
)

# --- command line tools ------------------------------------------------------------------------

add_executable(xrCompress
    tools/xrCompress/main.cpp
    tools/xrCompress/xrCompress.cpp
    tools/xrCompress/xrCompress.h
    tools/xrCompress/xrCompressDifference.cpp
)

add_executable(xrUnpack
    tools/xrUnpack/main.cpp
)

foreach (tool xrCompress xrUnpack)
    target_link_libraries(${tool}
        PRIVATE
        xrDevToolsArchive
        xrCore
        xrVfs
    )
    target_compile_features(${tool} PRIVATE cxx_std_20)
    target_compile_options(${tool} PRIVATE -Wall -Wextra -Werror)
    set_target_properties(${tool} PROPERTIES UNITY_BUILD OFF)
endforeach()
# Developer tools: not installed with the game package (XRay.Packaging).
