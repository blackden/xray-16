#pragma once

// L2 `scripting` (M3.5 #37): canonical service contract of the Lua script engine.
//
// Depends only on L0 + Lua/luabind. No GEnv / xrAPI: the engine that L3/L4 created is reachable
// through GetActiveScriptEngine(), errors go to an injected IScriptErrorSink.
// The legacy `CScriptEngine` API (`xrScriptEngine/script_engine.hpp`) stays public for L4
// (`xrGame`, `xrAICore`) until M4.1.

#include <memory>

extern "C"
{
    typedef struct lua_State lua_State;
}

class CScriptEngine;

namespace xray::scripting
{
// Receives every error the engine reports (script_log(Error), Lua syntax/runtime errors).
// Called on the thread that runs the script; must not throw.
class IScriptErrorSink
{
public:
    virtual ~IScriptErrorSink() = default;
    virtual void OnScriptError(const char* message) noexcept = 0;
};

struct ScriptEngineDesc
{
    bool is_editor{};
    bool with_profiler{};
    // Run `_G.script` from `$game_data$` after the VM is set up (off for tests/tools).
    bool load_global_namespace{};
    // Export every class registered through `xray::script_export::node` (SCRIPT_EXPORT).
    bool export_registered_classes{true};
    IScriptErrorSink* error_sink{};
};

class IScriptEngine
{
public:
    virtual ~IScriptEngine() = default;

    // Creates the Lua VM and makes it the active engine. False when already initialized or the
    // VM could not be created.
    virtual bool Initialize(const ScriptEngineDesc& desc) = 0;
    // Destroys the VM; the active engine is cleared if it was this one. Idempotent.
    virtual void Shutdown() = 0;
    [[nodiscard]] virtual bool IsInitialized() const = 0;

    // Compiles and runs `code` in the global namespace. False on a syntax or runtime error
    // (reported to the error sink), or when not initialized.
    virtual bool DoString(const char* chunk_name, const char* code) = 0;

    [[nodiscard]] virtual lua_State* LuaState() = 0;
    // Legacy engine behind the service (nullptr when not initialized).
    [[nodiscard]] virtual CScriptEngine* Legacy() = 0;

    virtual void SetErrorSink(IScriptErrorSink* sink) = 0;
};

// Owning service: Initialize() creates a `CScriptEngine`, Shutdown() deletes it.
std::unique_ptr<IScriptEngine> CreateScriptEngine();

// The engine scripts and script callbacks report to (replaces `GEnv.ScriptEngine` in L2).
// A `CScriptEngine` registers itself on construction when no engine is active and clears the
// slot on destruction; SetActiveScriptEngine() overrides it explicitly.
[[nodiscard]] CScriptEngine* GetActiveScriptEngine() noexcept;
void SetActiveScriptEngine(CScriptEngine* engine) noexcept;
} // namespace xray::scripting
