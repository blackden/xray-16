// L2 `scripting` (M3.5 #37): IScriptEngine service lifecycle without game data.
//
// Covers: Initialize/Shutdown (idempotent, re-initialize), the active-engine slot that replaces
// GEnv.ScriptEngine (set by Initialize, restored by Shutdown, nested services), DoString on
// valid / syntax-error / runtime-error chunks, Lua state visibility of globals, and that errors
// reach the injected IScriptErrorSink. No `$game_data$`, no `_G.script`, no exported classes.

#include "common/xr_test.hpp"

#include "core/xrCore.h"

#include "scripting/IScriptEngine.hpp"
#include "xrScriptEngine/script_callback_ex.h"
#include "xrScriptEngine/script_engine.hpp"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <string>
#include <thread>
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

void test_gc_concat_stress_and_gc64_pointer_range()
{
    constexpr int kCycles = 20;
    constexpr const char* kStressLua = R"lua(
        collectgarbage('setpause', 0)
        collectgarbage('setstepmul', 1000)

        local acc = ''
        for i = 1, 200 do
            local a = 'seg_' .. tostring(i)
            local b = '_mid_' .. tostring(i * 3)
            local c = '_tail_' .. tostring(i * 7)
            acc = a .. b .. c .. '_' .. tostring(#acc)
            if (i % 4) == 0 then
                collectgarbage('step', 1)
            end
        end

        local mt = {}
        mt.__concat = function(lhs, rhs)
            collectgarbage('step', 1)
            local ls = type(lhs) == 'table' and lhs.v or tostring(lhs)
            local rs = type(rhs) == 'table' and rhs.v or tostring(rhs)
            return setmetatable({ v = ls .. ':' .. rs }, mt)
        end

        local obj = setmetatable({ v = 'root' }, mt)
        for i = 1, 100 do
            local res = obj .. ('_k' .. tostring(i)) .. ('_m' .. tostring(i + 1))
            obj = setmetatable({ v = string.sub(res.v, 1, 32) }, mt)
            collectgarbage('step', 1)
        end

        gc_concat_ok = (#acc > 0 and #obj.v > 0) and 1 or 0
    )lua";

    ErrorSink sink;
    const auto service = CreateScriptEngine();

    for (int cycle = 0; cycle < kCycles; ++cycle)
    {
        CHECK(service->Initialize(TestDesc(&sink)));
        lua_State* L = service->LuaState();
        CHECK(L != nullptr);
        if (!L)
        {
            service->Shutdown();
            break;
        }

        const int top = lua_gettop(L);
        CHECK(service->DoString("=gc_concat_stress", kStressLua));
        CHECK_EQ(GlobalNumber(L, "gc_concat_ok"), lua_Number(1));

#if defined(XRAY_USE_LUAJIT) && XRAY_USE_LUAJIT && !defined(LUAJIT_DISABLE_GC64)
        if constexpr (sizeof(void*) == 8)
        {
            auto check_gc64_top = [L]()
            {
                const void* ptr = lua_topointer(L, -1);
                CHECK(ptr != nullptr);
                const auto addr = reinterpret_cast<std::uintptr_t>(ptr);
                CHECK_EQ(addr >> 47, std::uintptr_t{0});
                lua_pop(L, 1);
            };

            char str_buf[64];
            const int len = std::snprintf(str_buf, sizeof(str_buf), "gc64_probe_string_cycle_%d", cycle);
            CHECK(len > 0);
            lua_pushlstring(L, str_buf, static_cast<size_t>(len));
            check_gc64_top();

            lua_newtable(L);
            check_gc64_top();

            lua_pushinteger(L, cycle);
            lua_pushcclosure(L, [](lua_State*) -> int { return 0; }, 1);
            check_gc64_top();

            void* udata = lua_newuserdata(L, 64);
            CHECK(udata != nullptr);
            check_gc64_top();
        }
#endif

        CHECK_EQ(lua_gettop(L), top);
        CHECK(sink.errors.empty());

        service->Shutdown();
        CHECK(!service->IsInitialized());
    }
}

void test_script_callback_ex_self_assign()
{
    ErrorSink sink;
    const auto service = CreateScriptEngine();
    CHECK(service->Initialize(TestDesc(&sink)));
    lua_State* L = service->LuaState();
    CHECK(L != nullptr);
    if (!L)
    {
        service->Shutdown();
        return;
    }

    CHECK(service->DoString("=callback_setup", R"lua(
        cb_total = 0
        function cb_add(v)
            cb_total = cb_total + v
        end

        cb_obj = { sum = 0 }
        function cb_obj:add(v)
            self.sum = self.sum + v
        end
    )lua"));

    {
        CScriptCallbackEx<void> fn_cb;
        const luabind::object fn_obj = luabind::globals(L)["cb_add"];
        fn_cb.set(fn_obj);
        CHECK(static_cast<bool>(fn_cb));
        fn_cb(10);
        CHECK_EQ(GlobalNumber(L, "cb_total"), lua_Number(10));

        // Self-assignment must keep m_functor intact rather than clearing before copy.
        CScriptCallbackEx<void>& fn_alias = fn_cb;
        fn_cb = fn_alias;
        CHECK(static_cast<bool>(fn_cb));
        fn_cb(5);
        CHECK_EQ(GlobalNumber(L, "cb_total"), lua_Number(15));

        CScriptCallbackEx<void> method_cb;
        const luabind::object tbl_obj = luabind::globals(L)["cb_obj"];
        method_cb.set(tbl_obj["add"], tbl_obj);
        CHECK(static_cast<bool>(method_cb));
        method_cb(3);
        CHECK_EQ(luabind::object_cast<int>(tbl_obj["sum"]), 3);

        CScriptCallbackEx<void>& method_alias = method_cb;
        method_cb = method_alias;
        CHECK(static_cast<bool>(method_cb));
        CHECK(method_cb == method_alias);
        method_cb(4);
        CHECK_EQ(luabind::object_cast<int>(tbl_obj["sum"]), 7);

        fn_cb.clear();
        method_cb.clear();
    }

    CHECK(sink.errors.empty());
    service->Shutdown();
}

void test_lua_owner_thread_check()
{
    ErrorSink sink;
    const auto service = CreateScriptEngine();
    CHECK(service->Initialize(TestDesc(&sink)));
    CScriptEngine* const legacy = service->Legacy();
    CHECK(legacy != nullptr);
    if (!legacy)
    {
        service->Shutdown();
        return;
    }

    CHECK(legacy->IsOwnerThread());
    std::atomic<bool> worker_is_owner{true};
    std::thread worker([&]() { worker_is_owner.store(legacy->IsOwnerThread(), std::memory_order_release); });
    worker.join();
    CHECK(!worker_is_owner.load(std::memory_order_acquire));

    service->Shutdown();

    // Re-initializing on a different thread binds ownership to the new initializing thread.
    std::atomic<bool> reinit_ok{false};
    std::atomic<bool> reinit_worker_owner{false};
    std::atomic<bool> reinit_main_owner{true};
    std::atomic<bool> ready_for_main_check{false};
    std::atomic<bool> main_check_done{false};
    std::thread reinit_worker(
        [&]()
        {
            if (service->Initialize(TestDesc(&sink)))
            {
                reinit_ok.store(true, std::memory_order_release);
                if (CScriptEngine* const eng = service->Legacy())
                    reinit_worker_owner.store(eng->IsOwnerThread(), std::memory_order_release);
            }
            ready_for_main_check.store(true, std::memory_order_release);
            while (!main_check_done.load(std::memory_order_acquire))
                std::this_thread::yield();
            service->Shutdown();
        });

    while (!ready_for_main_check.load(std::memory_order_acquire))
        std::this_thread::yield();
    if (CScriptEngine* const eng = service->Legacy())
        reinit_main_owner.store(eng->IsOwnerThread(), std::memory_order_release);
    main_check_done.store(true, std::memory_order_release);
    reinit_worker.join();

    CHECK(reinit_ok.load(std::memory_order_acquire));
    CHECK(reinit_worker_owner.load(std::memory_order_acquire));
    CHECK(!reinit_main_owner.load(std::memory_order_acquire));
    CHECK(sink.errors.empty());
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
    test_gc_concat_stress_and_gc64_pointer_range();
    test_script_callback_ex_self_assign();
    test_lua_owner_thread_check();

    Core._destroy();
    return xr_test::finish("scripting_service");
}
