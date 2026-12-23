# L3 `engine` (M3.8 #40): CApplication headless boot, 5-frame loop and reverse-layer shutdown
# (`-platform null -nogame -nosound -max_frames 5 -fsltx <scratch>`), with `xrRenderNull`.
xr_add_l0_test(engine_smoke_test
    SOURCES engine_smoke_test.cpp
    LIBS xrEngine xrRenderNull xrCore xrVfs xrMiscMath
    LABELS engine
    LAYER l3
)
