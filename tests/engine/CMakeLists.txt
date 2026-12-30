# L3 `engine` (M3.8 #40): CApplication headless boot, 5-frame loop and reverse-layer shutdown
# (`-platform null -nogame -nosound -max_frames 5 -fsltx <scratch>`), with `xrRenderNull`.
xr_add_l0_test(engine_smoke_test
    SOURCES engine_smoke_test.cpp
    LIBS xrEngine xrRenderNull xrScriptEngine xrCDB xrCore xrVfs xrMiscMath
    LABELS engine
    LAYER l3
)
target_compile_options(engine_smoke_test PRIVATE -Wno-deprecated-enum-compare)

# L3 `engine` (M5.A-1 #97): multi-renderer std::span selection, `-renderer <token>` CLI
# precedence over user.ltx / legacy -r* flags, and SDL_WINDOW_METAL / SDL_WINDOW_VULKAN flags.
xr_add_l0_test(renderer_selection_test
    SOURCES renderer_selection_test.cpp
    LIBS xrEngine xrRenderNull xrScriptEngine xrCore xrVfs xrMiscMath
    LABELS engine
    LAYER l3
)
target_compile_options(renderer_selection_test PRIVATE -Wno-deprecated-enum-compare)

# L3 `engine` (M3 #173): [LOAD_STATS] formatting, LoadDrawThrottle policy,
# ScopedLoadPhaseTimer delta exclusion, and IGame_Persistent load session guards.
xr_add_l0_test(load_stats_and_throttle
    SOURCES load_stats_and_throttle_test.cpp
    LIBS xrEngine xrRenderNull xrScriptEngine xrCDB xrCore xrVfs xrMiscMath
    LABELS engine
    LAYER l3
)
target_compile_options(load_stats_and_throttle PRIVATE -Wno-deprecated-enum-compare)

# L3 `engine` (Wave B / M6 B2-L3): dormant UB, strict-weak-ordering comparators,
# LightAnimLibrary fmod/bounds, CameraManager zero-width guard, and shutdown member-init.
xr_add_l0_test(engine_ub_and_timing_test
    SOURCES ub_and_timing_test.cpp
    LIBS xrEngine xrRenderNull xrScriptEngine xrCDB xrCore xrVfs xrMiscMath
    LABELS engine
    LAYER l3
)
target_compile_options(engine_ub_and_timing_test PRIVATE -Wno-deprecated-enum-compare)
