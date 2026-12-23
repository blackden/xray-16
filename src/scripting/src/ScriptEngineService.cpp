// L2 `scripting` (M3.5 #37): IScriptEngine service over the legacy CScriptEngine and the
// active-engine slot that replaces `GEnv.ScriptEngine` inside L2.

#include "pch.hpp"

#include "scripting/IScriptEngine.hpp"
#include "xrScriptEngine/script_engine.hpp"

#include <atomic>

namespace xray::scripting
{
namespace
{
std::atomic<CScriptEngine*> g_active_engine{nullptr};

class ScriptEngineService final : public IScriptEngine
{
public:
    ~ScriptEngineService() override { Shutdown(); }

    bool Initialize(const ScriptEngineDesc& desc) override
    {
        if (m_engine)
            return false;

        if (desc.error_sink)
            m_sink = desc.error_sink;
        m_previous = GetActiveScriptEngine();
        m_engine = xr_new<CScriptEngine>(desc.is_editor, desc.with_profiler);
        m_engine->SetErrorSink(m_sink);
        SetActiveScriptEngine(m_engine);

        const auto exporter = desc.export_registered_classes ? &script_export::node::export_all : nullptr;
        m_engine->init(exporter, desc.load_global_namespace);
        if (!m_engine->lua())
        {
            Shutdown();
            return false;
        }
        return true;
    }

    void Shutdown() override
    {
        if (!m_engine)
            return;
        // ~CScriptEngine() clears the active slot when it holds this engine; hand it back to the
        // engine that was active before Initialize().
        const bool was_active = GetActiveScriptEngine() == m_engine;
        xr_delete(m_engine);
        if (was_active)
            SetActiveScriptEngine(m_previous);
        m_previous = nullptr;
    }

    [[nodiscard]] bool IsInitialized() const override { return m_engine != nullptr; }

    bool DoString(const char* chunk_name, const char* code) override
    {
        if (!m_engine || !code)
            return false;

        lua_State* L = m_engine->lua();
        const int top = lua_gettop(L);
        const pcstr name = chunk_name ? chunk_name : "=do_string";
        if (!m_engine->load_buffer(L, code, xr_strlen(code), name))
        {
            lua_settop(L, top);
            return false;
        }
        const int error = lua_pcall(L, 0, 0, 0);
        if (error)
        {
            CScriptEngine::print_output(L, name, error);
            lua_settop(L, top);
            return false;
        }
        lua_settop(L, top);
        return true;
    }

    [[nodiscard]] lua_State* LuaState() override { return m_engine ? m_engine->lua() : nullptr; }
    [[nodiscard]] CScriptEngine* Legacy() override { return m_engine; }

    void SetErrorSink(IScriptErrorSink* sink) override
    {
        m_sink = sink;
        if (m_engine)
            m_engine->SetErrorSink(sink);
    }

private:
    CScriptEngine* m_engine{};
    CScriptEngine* m_previous{};
    IScriptErrorSink* m_sink{};
};
} // namespace

std::unique_ptr<IScriptEngine> CreateScriptEngine()
{
    return std::make_unique<ScriptEngineService>();
}

CScriptEngine* GetActiveScriptEngine() noexcept
{
    return g_active_engine.load(std::memory_order_acquire);
}

void SetActiveScriptEngine(CScriptEngine* engine) noexcept
{
    g_active_engine.store(engine, std::memory_order_release);
}
} // namespace xray::scripting
