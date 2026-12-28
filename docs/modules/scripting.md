# Module: scripting (Layer L2)

## Purpose
Lua scripting of the engine: the LuaJIT VM, luabind class export, script
processes/threads, the script debugger and profiler — behind one service
interface, `xray::scripting::IScriptEngine`. CMake `STATIC` target
`xrScriptEngine` (alias `xrScripting`; old name kept for unmigrated L3/L4
consumers), sources in `src/scripting/` (moved from `src/xrScriptEngine/`,
M3.5 #37).

## Allowed Dependencies
- Lower layers: L0 `core` (`PUBLIC xrCore`), `vfs` (`PUBLIC xrVfs`), `math`
  (`PUBLIC xrMiscMath`).
- External libraries: `xrLuabind` (`PUBLIC`: luabind is part of the legacy
  public API), `xrLuaFix` (`PRIVATE`), LuaJIT through `xrLuabind`.
- Forbidden: L1 `platform`, L2 peers (`audio`, `render`, `physics`,
  `ui_core`), L3 `xrEngine`, L4 `xrGame`/`xrServerEntities`, `xrAPI`/`GEnv`,
  `${XRAY_SOURCE_DIR}/src` root includes.
- Build flags: `cxx_std_20` (`PUBLIC`), `-Wall -Wextra -Werror` (`PRIVATE`).

## Public Contract (`include/`)
- `scripting/IScriptEngine.hpp` (canonical; no luabind, no engine types):
  - `IScriptEngine` — `Initialize(ScriptEngineDesc)`, `Shutdown()`
    (idempotent), `IsInitialized()`, `DoString(chunk, code)`, `LuaState()`,
    `Legacy()` (the `CScriptEngine` behind it), `SetErrorSink()`.
  - `ScriptEngineDesc` — `is_editor`, `with_profiler`,
    `load_global_namespace` (run `_G.script` from `$game_data$`),
    `export_registered_classes` (run every `SCRIPT_EXPORT` /
    `DECLARE_SCRIPT_REGISTER_FUNCTION` node), `error_sink`.
  - `IScriptErrorSink::OnScriptError(const char*) noexcept` — receives every
    `script_log(Error)`, Lua syntax and runtime error.
  - `CreateScriptEngine()` — owning service (`unique_ptr`).
  - `GetActiveScriptEngine()` / `SetActiveScriptEngine()` — the engine scripts
    and callbacks report to; replaces `GEnv.ScriptEngine` inside L2.
- `xrScriptEngine/*.hpp` (transitional, for L3/L4 until M4.1):
  `script_engine.hpp` (`CScriptEngine`), `script_space.hpp` (luabind),
  `ScriptExporter.hpp` (`xray::script_export::node`,
  `DECLARE_SCRIPT_REGISTER_FUNCTION`), `ScriptExportMacros.hpp`,
  `script_callback_ex.h`, `Functor.hpp`, `script_process.hpp`,
  `script_debugger*.hpp`, `script_profiler*.hpp`, `script_lua_helper.hpp`,
  `script_snapshot_iterator.hpp`, `script_callStack.hpp`. New code uses
  `scripting/IScriptEngine.hpp`.

## Invariants & Ownership
- Active engine: a `CScriptEngine` registers itself as active on construction
  when no engine is active and clears the slot on destruction.
  `IScriptEngine::Initialize()` makes its engine active; `Shutdown()` hands the
  slot back to the engine that was active before (nested services restore
  correctly). The slot is an atomic pointer; the VM itself is single-threaded
  (owner thread tracked atomically via `IsOwnerThread()` and enforced by
  `VerifyLuaOwnerThread()` in `lua()`, `functor()`, `function_object()`,
  `collect_all_garbage()`, `load_buffer()`, `process_file()`, and
  `process_file_if_exists()`, updated on ctor/`init()`/`reinit()`).
- L3/L4 still read `GEnv.ScriptEngine` (written by the game module); inside
  `src/scripting/` only `GetActiveScriptEngine()` is used.
- Errors: `CScriptEngine::script_log(Error, …)` forwards to the injected
  `IScriptErrorSink`; without a sink they only go to the log.
- Game data is optional: without a mounted `$game_data$` the default Lua
  `require` searchers stay; `-dump_bindings` writes through `FS`.
- Class export order: `xray::script_export::node::export_all()` sorts nodes by
  their declared dependencies (`DECLARE_SCRIPT_REGISTER_FUNCTION(Base)`).
  Physics bindings are exported from L4 (`src/xrGame/PhysicsScriptExport.cpp`),
  not from `src/physics/`.
- LuaJIT allocator (`lua_alloc` in `src/script_engine.cpp`): wraps
  `xr_realloc` / `xr_free`; in 64-bit `GC64` mode (`XRAY_USE_LUAJIT &&
  !LUAJIT_DISABLE_GC64`), enforces the 47-bit pointer invariant
  (`(uintptr_t(ptr) >> 47) == 0`) on every non-null allocation and fails closed
  via `FATAL_F` + `std::abort()`. `xrLuaJIT` builds at `-O2` with
  `${XRAY_LEGACY_ALIASING_FLAGS}` (`-fno-strict-aliasing`) and exports
  `LUAJIT_DISABLE_GC64` publicly when enabled.

## Engine wiring
- `xrEngine`, `xrUICore`, `xrAICore`, `xrGame` link `xrScriptEngine`; the game
  module creates the `CScriptEngine` and publishes it as `GEnv.ScriptEngine`;
  `EngineContext::script_engine` mirrors it (`SyncGameFromLegacy()`).
- `xrPhysics` no longer links `xrScriptEngine` (M3.5 #37).

## Verification
- Unit tests: `ctest -L scripting` (`tests/scripting/scripting_service_test.cpp`,
  label `l2`): lifecycle and idempotent shutdown, re-initialize, active-engine
  slot (nested services), `DoString` success / syntax error / runtime error with
  a balanced Lua stack, error sink swap. No game data.
- Layer graph: `xr-dev graph scripting` — `0` forbidden includes, `0` singleton
  references, `has_root_src_include: false`.
- Build: `xr-dev build linux-headless-debug --target xrScriptEngine --errors-only`.

## Open items
- M4.1: L4 moves from `GEnv.ScriptEngine` / `xrScriptEngine/*` to
  `IScriptEngine`; then the transitional headers become private.
- `luabind` stays a `PUBLIC` dependency while L4 writes bindings directly.
