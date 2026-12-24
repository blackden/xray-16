# L1 `platform` (M2.5 #27): backend selection, `null` backend bookkeeping and the pure
# display / input rules behind the macOS SDL3 window and input fixes. No display needed:
# nothing here initialises SDL video.
xr_add_l0_test(platform_backend      SOURCES platform_backend_test.cpp      LIBS xrPlatform LABELS platform LAYER l1)
xr_add_l0_test(platform_display_math SOURCES platform_display_math_test.cpp LIBS xrPlatform LABELS platform LAYER l1)
xr_add_l0_test(platform_text_input   SOURCES platform_text_input_test.cpp   LIBS xrPlatform LABELS platform LAYER l1 ICONV)
xr_add_l0_test(platform_alert        SOURCES platform_alert_test.cpp        LIBS xrPlatform LABELS platform LAYER l1)
