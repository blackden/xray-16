# L2 `ui_core` (M3.5 #37): UIContext install, mock engine services, ShaderHandle, reset listeners,
# 1024x768 / widescreen / Retina display_scale (#101) math, UICore lifecycle + scissor stack.
xr_add_l0_test(ui_core SOURCES ui_core_test.cpp LIBS xrUICore xrVfs xrCore xrMiscMath LABELS ui_core LAYER l2)
