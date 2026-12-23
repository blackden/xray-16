# L2 `devtools` (M3.6 #38): IDevTools lifecycle / state machine / input / multi-viewport callbacks
# on a mock IDevToolsHost (no SDL, no GL), RendererPlayground + GLErrorRing, WeatherGatePanel,
# ALifeInspector, BuildInfo, and the Archive.hpp + xrCompress / xrUnpack round trip on temp files.
xr_add_l0_test(devtools_service
    SOURCES devtools_test.cpp
    LIBS xrDevTools xrDevToolsArchive xrCore xrVfs xrMiscMath
    LABELS devtools
    LAYER l2
)
target_compile_definitions(devtools_service PRIVATE
    XRAY_TEST_FORK_VERSION="${XRAY_FORK_VERSION}"
    XRAY_TEST_XRCOMPRESS="$<TARGET_FILE:xrCompress>"
    XRAY_TEST_XRUNPACK="$<TARGET_FILE:xrUnpack>"
)
# The CLI round trip runs the real executables.
add_dependencies(devtools_service xrCompress xrUnpack)
