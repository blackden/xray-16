# L2 `scripting` (M3.5 #37): Lua script engine. Canonical contract `scripting/IScriptEngine.hpp`;
# the legacy `CScriptEngine` API stays public under `include/xrScriptEngine/` for L3/L4 until M4.1.
# Depends only on L0 (xrCore, xrVfs, xrMiscMath) + xrLuabind (PUBLIC) / xrLuaFix (PRIVATE).
# No xrAPI / GEnv: the active engine is `xray::scripting::GetActiveScriptEngine()`.
# Target name `xrScriptEngine` is kept for unmigrated consumers; `xrScripting` is an alias.
add_library(xrScriptEngine STATIC)
add_library(xrScripting ALIAS xrScriptEngine)

target_sources(xrScriptEngine PRIVATE
    # Public: service contract
    include/scripting/IScriptEngine.hpp

    # Public: transitional legacy API (L3/L4 include `xrScriptEngine/*`)
    include/xrScriptEngine/Functor.hpp
    include/xrScriptEngine/ScriptExportMacros.hpp
    include/xrScriptEngine/ScriptExporter.hpp
    include/xrScriptEngine/script_callback_ex.h
    include/xrScriptEngine/script_callStack.hpp
    include/xrScriptEngine/script_debugger.hpp
    include/xrScriptEngine/script_debugger_messages.hpp
    include/xrScriptEngine/script_debugger_threads.hpp
    include/xrScriptEngine/script_engine.hpp
    include/xrScriptEngine/script_lua_helper.hpp
    include/xrScriptEngine/script_process.hpp
    include/xrScriptEngine/script_profiler.hpp
    include/xrScriptEngine/script_profiler_portions.hpp
    include/xrScriptEngine/script_snapshot_iterator.hpp
    include/xrScriptEngine/script_space.hpp
    include/xrScriptEngine/script_space_forward.hpp
    include/xrScriptEngine/xrScriptEngine.hpp

    # Service front end
    src/ScriptEngineService.cpp

    # Engine, export, process, threads
    src/BindingsDumper.cpp
    src/BindingsDumper.hpp
    src/ScriptEngineScript.cpp
    src/ScriptEngineScript.hpp
    src/ScriptExporter.cpp
    src/script_engine.cpp
    src/script_process.cpp
    src/script_stack_tracker.cpp
    src/script_stack_tracker.hpp
    src/script_thread.cpp
    src/script_thread.hpp
    src/xrScriptEngine.cpp

    # Debugger and profiler
    src/mslotutils.h
    src/script_callStack.cpp
    src/script_debugger.cpp
    src/script_debugger_threads.cpp
    src/script_lua_helper.cpp
    src/script_profiler.cpp

    src/pch.cpp
    src/pch.hpp
)

target_include_directories(xrScriptEngine
    PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"

    PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_link_libraries(xrScriptEngine
    PUBLIC
    xrCore
    xrVfs
    xrMiscMath
    xrLuabind

    PRIVATE
    xrLuaFix
)

target_compile_definitions(xrScriptEngine
    PUBLIC
    XRAY_USE_LUAJIT=$<BOOL:${XRAY_USE_LUAJIT}>
)

target_compile_features(xrScriptEngine PUBLIC cxx_std_20)

target_compile_options(xrScriptEngine PRIVATE -Wall -Wextra -Werror)

set_target_properties(xrScriptEngine PROPERTIES
    PREFIX ""
)

target_precompile_headers(xrScriptEngine
    PRIVATE
    src/pch.hpp
)
