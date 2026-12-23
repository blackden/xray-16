# L2 `scripting` (M3.5 #37): IScriptEngine service lifecycle, the active-engine slot (replaces
# GEnv.ScriptEngine), DoString and the injected error sink. No game data, no exported classes.
xr_add_l0_test(scripting_service SOURCES scripting_service_test.cpp LIBS xrScriptEngine LABELS scripting LAYER l2)
