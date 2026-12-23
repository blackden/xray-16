// L2 `scripting` (M3.5 #37): IScriptEngine service lifecycle without game data.
//
// Covers: Initialize/Shutdown (idempotent, re-initialize), the active-engine slot that replaces
// GEnv.ScriptEngine (set by Initialize, restored by Shutdown, nested services), DoString on
// valid / syntax-error / runtime-error chunks, Lua state visibility of globals, and that errors
// reach the injected IScriptErrorSink. No `$game_data$`, no `_G.script`, no exported classes.

#include "common/xr_test.hpp"

#include "core/xrCore.h"

#include "scripting/IScriptEngine.hpp"
#include "xrScriptEngine/script_engine.hpp"

#include <string>
#include <vector>

namespace
{
using xray::scripting::CreateScriptEngine;
using xray::scripting::GetActiveScriptEngine;
using xray::scripting::IScriptEngine;
using xray::scripting::ScriptEngineDesc;

struct ErrorSink final : xray::scripting::IScriptErrorSink
{
    std::vector<std::string> errors;
    void OnScriptError(const char* message) noexcept override { errors.emplace_back(message ? message : ""); }
};

ScriptEngineDesc TestDesc(ErrorSink* sink)
{
    ScriptEngineDesc desc;
    desc.load_global_namespace = false;
    desc.export_registered_classes = false;
    desc.error_sink = sink;
    return desc;
}

lua_Number GlobalNumber(lua_State* L, const char* name)
{
    lua_getglobal(L, name);
    const lua_Number value = lua_tonumber(L, -1);
    lua_pop(L, 1);
    return value;
}

void test_lifecycle()
{
    CHECK(GetActiveScriptEngine() == nullptr);
    {
        const auto service = CreateScriptEngine();
        CHECK(!service->IsInitialized());
        CHECK(service->LuaState() == nullptr);
        CHECK(service->Legacy() == nullptr);
        CHECK(!service->DoString("=noop", "x = 1")); // not initialized

        ErrorSink sink;
        CHECK(service->Initialize(TestDesc(&sink)));
        CHECK(service->IsInitialized());
        CHECK(service->LuaState() != nullptr);
        CHECK(service->Legacy() != nullptr);
        CHECK(GetActiveScriptEngine() == service->Legacy());
        CHECK(!service->Initialize(TestDesc(&sink))); // already initialized

        service->Shutdown();
        CHECK(!service->IsInitialized());
        CHECK(GetActiveScriptEngine() == nullptr);
        service->Shutdown(); // idempotent

        CHECK(service->Initialize(TestDesc(&sink))); // re-initialize after shutdown
        CHECK(GetActiveScriptEngine() == service->Legacy());
    } // destructor shuts down
    CHECK(GetActiveScriptEngine() == nullptr);
}

void test_do_string()
{
    ErrorSink sink;
    const auto service = CreateScriptEngine();
    CHECK(service->Initialize(TestDesc(&sink)));
    lua_State* L = service->LuaState();
    const int top = lua_gettop(L);

    CHECK(service->DoString("=ok", "answer = 6 * 7"));
    CHECK_EQ(GlobalNumber(L, "answer"), lua_Number(42));
    CHECK(service->DoString(nullptr, "answer = answer + 1")); // default chunk name
    CHECK_EQ(GlobalNumber(L, "answer"), lua_Number(43));
    CHECK(service->DoString("=stdlib", "s = string.format('%d', math.floor(2.5)); n = #s"));
    CHECK_EQ(GlobalNumber(L, "n"), lua_Number(1));
    CHECK(sink.errors.empty());

    CHECK(!service->DoString("=syntax", "this is not lua"));
    CHECK(!sink.errors.empty());
    const size_t after_syntax = sink.errors.size();

    CHECK(!service->DoString("=runtime", "error('boom')"));
    CHECK(sink.errors.size() > after_syntax);

    CHECK(!service->DoString("=null", nullptr));
    CHECK_EQ(lua_gettop(L), top); // the stack is balanced after successes and failures
}

void test_nested_services_restore_active_engine()
{
    ErrorSink sink;
    const auto outer = CreateScriptEngine();
    CHECK(outer->Initialize(TestDesc(&sink)));
    {
        const auto inner = CreateScriptEngine();
        CHECK(inner->Initialize(TestDesc(&sink)));
        CHECK(GetActiveScriptEngine() == inner->Legacy());
        CHECK(inner->LuaState() != outer->LuaState());
        inner->Shutdown();
        CHECK(GetActiveScriptEngine() == outer->Legacy());
    }
    outer->Shutdown();
    CHECK(GetActiveScriptEngine() == nullptr);
}

void test_set_error_sink_after_initialize()
{
    ErrorSink first;
    ErrorSink second;
    const auto service = CreateScriptEngine();
    CHECK(service->Initialize(TestDesc(&first)));
    service->SetErrorSink(&second);
    CHECK(!service->DoString("=syntax", "local = 1"));
    CHECK(first.errors.empty());
    CHECK(!second.errors.empty());
    service->SetErrorSink(nullptr);
    CHECK(!service->DoString("=syntax", "local = 1")); // no sink: still reported as failure
}
} // namespace

int main()
{
    // Lua chunk names and script logs are shared_str: the string container must exist.
    Core.Initialize("scripting_service", "", /*init_fs=*/false);

    test_lifecycle();
    test_do_string();
    test_nested_services_restore_active_engine();
    test_set_error_sink_after_initialize();

    Core._destroy();
    return xr_test::finish("scripting_service");
}
