#include "stdafx.h"

#include "RenderEngineHost.h"

#include "CustomHUD.h"
#include "GameFont.h"
#include "Environment.h"
#include "IGame_Level.h"
#include "IGame_Persistent.h"
#include "XR_IOConsole.h"
#include "xr_ioc_cmd.h"
#include "xr_object.h"
#include "xrTheora_Surface.h"

#include "render/RenderConsole.hpp"
#include "render/RenderEnvironment.hpp"
#include "render/RenderTypes.hpp"

#include "xrScriptEngine/script_engine.hpp"

extern bool g_bRendering;
extern float psVisDistance;

namespace xray::engine
{
namespace
{
using render::IRenderConsoleCommand;

// --- Console -------------------------------------------------------------------------------
// The options UI reads typed commands (`CConsole::GetFloat()` does a dynamic_cast to CCC_Float,
// and so on), so each L2 command is wrapped in the legacy class of its Kind, bound to the same
// value, while every call the console makes goes back to the L2 command.
template <class Base> class ConsoleAdapter : public Base
{
public:
    using typename Base::TInfo;
    using typename Base::TStatus;
    using typename Base::vecTips;

    template <class... Args>
    explicit ConsoleAdapter(IRenderConsoleCommand& command, Args&&... args)
        : Base(command.Name(), std::forward<Args>(args)...), m_command(command)
    {
        this->bLowerCaseArgs = command.LowerCaseArgs();
        this->bEmptyArgsHandled = command.EmptyArgsHandled();
    }

    void Execute(pcstr args) override { m_command.Execute(args); }
    void GetStatus(TStatus& S) override { m_command.GetStatus(S); }
    void Info(TInfo& I) override { m_command.Info(I); }
    void fill_tips(vecTips& tips, u32 mode) override
    {
        m_command.fill_tips(tips, mode);
        // The legacy Mask / Token tips list the choices only; the others end with the history.
        if constexpr (!std::is_same_v<Base, ::CCC_Mask> && !std::is_same_v<Base, ::CCC_Token>)
            this->add_LRU_to_tips(tips);
    }
    void Save(IWriter* F) override
    {
        if (m_command.Savable())
            Base::Save(F);
    }

protected:
    IRenderConsoleCommand& m_command;
};

// Token lists of some render commands are built at runtime: always ask the L2 command.
class TokenAdapter final : public ConsoleAdapter<::CCC_Token>
{
public:
    TokenAdapter(IRenderConsoleCommand& command, u32* value) : ConsoleAdapter(command, value, command.GetToken()) {}
    const xr_token* GetToken() noexcept override { return m_command.GetToken(); }
};

std::unique_ptr<IConsole_Command> MakeConsoleAdapter(IRenderConsoleCommand& command)
{
    using Kind = IRenderConsoleCommand::Kind;
    const IRenderConsoleCommand::Binding b = command.GetBinding();
    switch (command.GetKind())
    {
    case Kind::Mask:
        return std::make_unique<ConsoleAdapter<::CCC_Mask>>(command, b.mask_value, b.mask);
    case Kind::Token:
        return std::make_unique<TokenAdapter>(command, b.token_value);
    case Kind::Float:
        return std::make_unique<ConsoleAdapter<::CCC_Float>>(command, b.float_value, b.float_min, b.float_max);
    case Kind::Integer:
        return std::make_unique<ConsoleAdapter<::CCC_Integer>>(command, b.int_value, b.int_min, b.int_max);
    case Kind::Vector3:
        return std::make_unique<ConsoleAdapter<::CCC_Vector3>>(command, b.vector_value, b.vector_min, b.vector_max);
    case Kind::Plain:
        break;
    }
    return std::make_unique<ConsoleAdapter<IConsole_Command>>(command);
}

// --- Shader scripts ------------------------------------------------------------------------
// A private Lua state for the shader blenders (the old `CResourceManager::ScriptEngine` member).
class ShaderScriptRegistrar final : public render::IShaderScriptRegistrar
{
public:
    bool Initialize(Exporter exporter) override
    {
        m_engine = std::make_unique<CScriptEngine>();
        m_engine->init(exporter, false);
        return true;
    }
    void Shutdown() override
    {
        if (m_engine)
            m_engine->unload();
        m_engine.reset();
    }
    void LoadFileIntoNamespace(const char* file_name, const char* name_space) override
    {
        VERIFY(m_engine);
        m_engine->load_file_into_namespace(file_name, name_space);
    }
    bool HasFunction(const char* name_space, const char* function_name) override
    {
        return m_engine && m_engine->object(name_space, function_name, LUA_TFUNCTION);
    }
    const char* GlobalNamespace() const override { return CScriptEngine::GlobalNamespace; }
    lua_State* GetLuaState() override { return m_engine ? m_engine->lua() : nullptr; }

private:
    std::unique_ptr<CScriptEngine> m_engine;
};

// --- Video ---------------------------------------------------------------------------------
class TheoraVideoSource final : public render::IRenderVideoSource
{
public:
    bool Load(const char* file_name) override { return m_surface.Load(file_name); }
    bool Valid() override { return m_surface.Valid(); }
    u32 Width(bool real_size) override { return m_surface.Width(real_size); }
    u32 Height(bool real_size) override { return m_surface.Height(real_size); }
    bool Update(u32 time_ms) override { return m_surface.Update(time_ms); }
    void DecompressFrame(u32* dst, u32 width, int& count) override { m_surface.DecompressFrame(dst, width, count); }
    void Play(bool looped, u32 time_ms) override { m_surface.Play(looped, time_ms); }
    void Pause(bool paused) override { m_surface.Pause(paused); }
    void Stop() override { m_surface.Stop(); }
    bool IsPlaying() override { return m_surface.IsPlaying(); }

private:
    CTheoraSurface m_surface;
};

// --- Render phase --------------------------------------------------------------------------
class RenderPhaseAdapter final : public pureRender
{
public:
    explicit RenderPhaseAdapter(render::IRenderPhaseCallback& callback) : m_callback(callback) {}
    void OnRender() override { m_callback.OnRenderPhase(); }

private:
    render::IRenderPhaseCallback& m_callback;
};

// --- Host ----------------------------------------------------------------------------------
class RenderEngineHost final : public render::IRenderEngineHost
{
public:
    RenderEngineHost()
        : m_state{xray::engine::GetDevice().dwWidth,
                  xray::engine::GetDevice().dwHeight,
                  xray::engine::GetDevice().dwFrame,
                  xray::engine::GetDevice().dwTimeGlobal,
                  xray::engine::GetDevice().dwTimeContinual,
                  xray::engine::GetDevice().fTimeDelta,
                  xray::engine::GetDevice().fTimeGlobal,
                  xray::engine::GetDevice().b_is_Ready,
                  xray::engine::GetDevice().vCameraPosition,
                  xray::engine::GetDevice().vCameraDirection,
                  xray::engine::GetDevice().vCameraTop,
                  xray::engine::GetDevice().vCameraRight,
                  xray::engine::GetDevice().vCameraPositionSaved,
                  xray::engine::GetDevice().vCameraDirectionSaved,
                  xray::engine::GetDevice().mView,
                  xray::engine::GetDevice().mInvView,
                  xray::engine::GetDevice().mProject,
                  xray::engine::GetDevice().mFullTransform,
                  xray::engine::GetDevice().mInvFullTransform,
                  xray::engine::GetDevice().fFOV,
                  xray::engine::GetDevice().fASPECT,
                  psDeviceFlags,
                  psDeviceMode,
                  psTextureLOD,
                  psVisDistance,
                  psHUD_Flags,
                  g_bRendering}
    {
    }

    // Device
    render::RenderDeviceState& State() override { return m_state; }
    void SetNearer(bool enabled) override { xray::engine::GetDevice().SetNearer(enabled); }
    bool RenderBegin() override { return xray::engine::GetDevice().RenderBegin(); }
    void RenderEnd() override { xray::engine::GetDevice().RenderEnd(); }
    float GetRenderTotalMs() const override { return xray::engine::GetDevice().GetStats().RenderTotal.result; }
    void AddRenderPhaseCallback(render::IRenderPhaseCallback* callback, int priority) override
    {
        VERIFY(callback);
        auto& adapter = m_phase_callbacks[callback];
        if (adapter)
            return; // already registered: a second seqRender entry would run the phase twice
        adapter = std::make_unique<RenderPhaseAdapter>(*callback);
        xray::engine::GetDevice().seqRender.Add(adapter.get(), priority);
    }
    void RemoveRenderPhaseCallback(render::IRenderPhaseCallback* callback) override
    {
        const auto it = m_phase_callbacks.find(callback);
        if (it == m_phase_callbacks.end())
            return;
        xray::engine::GetDevice().seqRender.Remove(it->second.get());
        m_phase_callbacks.erase(it);
    }
    bool IsDebugMode() const override { return bDebug; }
    bool IsMtJobSystemEnabled() const override { return xray::engine::GetDevice().IsMtJobSystemEnabled(); }

    // Level
    bool IsLevelLoaded() const override { return xray::engine::GetGameLevel() != nullptr; }
    CObjectSpace& ObjectSpace() override
    {
        VERIFY(xray::engine::GetGameLevel());
        return xray::engine::GetGameLevel()->ObjectSpace;
    }
    render::IRenderHud* HUD() override
    {
        return xray::engine::GetGameLevel() ? xray::engine::GetGameLevel()->pHUD : nullptr;
    }
    IRenderable* ViewEntityRenderable() override
    {
        IGameObject* entity =
            xray::engine::GetGameLevel() ? xray::engine::GetGameLevel()->CurrentViewEntity() : nullptr;
        return entity;
    }
    ISpatial* ViewEntitySpatial() override
    {
        IGameObject* entity =
            xray::engine::GetGameLevel() ? xray::engine::GetGameLevel()->CurrentViewEntity() : nullptr;
        return entity;
    }
    IGameObject* AsGameObject(IRenderable* renderable) override { return dynamic_cast<IGameObject*>(renderable); }
    shared_str LevelName() const override
    {
        return xray::engine::GetGameLevel() ? xray::engine::GetGameLevel()->name() : shared_str{};
    }

    // Game session
    // References cannot be null-guarded: callers run only while the game session exists.
    render::IEnvironmentSource& Environment() override
    {
        VERIFY(g_pGamePersistent);
        return g_pGamePersistent->Environment();
    }
    ISpatial_DB& SpatialSpace() override
    {
        VERIFY(g_pGamePersistent);
        return g_pGamePersistent->SpatialSpace;
    }
    ShadersExternalData& ShaderConstants() override
    {
        VERIFY(g_pGamePersistent);
        return *g_pGamePersistent->m_pGShaderConstants;
    }
    // The render console runs from user.ltx (r2_dof, ...) before the game session exists, so every
    // call that reaches g_pGamePersistent must survive its absence.
    pcstr GameTypeName() const override
    {
        return g_pGamePersistent ? g_pGamePersistent->m_game_params.m_game_type : "";
    }
    void LoadBegin() override
    {
        if (g_pGamePersistent)
            g_pGamePersistent->LoadBegin();
    }
    void LoadTitle(pcstr string_table_id) override
    {
        if (g_pGamePersistent)
            g_pGamePersistent->LoadTitle(string_table_id);
    }
    void LoadEnd() override
    {
        if (g_pGamePersistent)
            g_pGamePersistent->LoadEnd();
    }
    void OnSectorChanged(int sector_id) override
    {
        if (g_pGamePersistent)
            g_pGamePersistent->OnSectorChanged(static_cast<IRender_Sector::sector_id_t>(sector_id));
    }
    bool MainMenuCanSkipScene() const override
    {
        IMainMenu* menu = g_pGamePersistent ? g_pGamePersistent->m_pMainMenu : nullptr;
        return menu && menu->CanSkipSceneRendering();
    }
    bool MainMenuActiveOrLevelNotExist() const override
    {
        return !g_pGamePersistent || g_pGamePersistent->MainMenuActiveOrLevelNotExist();
    }
    bool OnRenderPPUI_query() override { return g_pGamePersistent && g_pGamePersistent->OnRenderPPUI_query(); }
    void OnRenderPPUI_main() override
    {
        if (g_pGamePersistent)
            g_pGamePersistent->OnRenderPPUI_main();
    }
    void OnRenderPPUI_PP() override
    {
        if (g_pGamePersistent)
            g_pGamePersistent->OnRenderPPUI_PP();
    }
    void GetCurrentDof(Fvector3& dof) override
    {
        if (g_pGamePersistent)
            g_pGamePersistent->GetCurrentDof(dof);
        else
            dof.set(-1.4f, 0.0f, 250.f); // IGame_Persistent::GetCurrentDof default
    }
    void SetBaseDof(const Fvector3& dof) override
    {
        if (g_pGamePersistent)
            g_pGamePersistent->SetBaseDof(dof);
    }

    // Console
    void ExecuteConsole(pcstr command) override
    {
        if (xray::engine::GetConsole())
            xray::engine::GetConsole()->Execute(command);
    }
    void AddConsoleCommand(IRenderConsoleCommand* command) override
    {
        VERIFY(command);
        auto& adapter = m_console_commands[command];
        if (adapter && xray::engine::GetConsole())
            xray::engine::GetConsole()->RemoveCommand(adapter.get());
        adapter = MakeConsoleAdapter(*command);
        if (xray::engine::GetConsole())
            xray::engine::GetConsole()->AddCommand(adapter.get());
    }
    void RemoveConsoleCommand(IRenderConsoleCommand* command) override
    {
        // The legacy destructor takes the command out of the console.
        m_console_commands.erase(command);
    }

    // Services
    render::IShaderScriptRegistrar& ShaderScripts() override { return m_shader_scripts; }
    render::IRenderVideoSource* CreateVideoSource() override { return xr_new<TheoraVideoSource>(); }
    void DestroyVideoSource(render::IRenderVideoSource*& source) override { xr_delete(source); }
    IGameFont* CreateGameFont(pcstr section) override { return xr_new<CGameFont>(section); }
    void DestroyGameFont(IGameFont*& font) override { xr_delete(font); }

private:
    render::RenderDeviceState m_state;
    xr_map<render::IRenderPhaseCallback*, std::unique_ptr<RenderPhaseAdapter>> m_phase_callbacks;
    xr_map<IRenderConsoleCommand*, std::unique_ptr<IConsole_Command>> m_console_commands;
    ShaderScriptRegistrar m_shader_scripts;
};
} // namespace

render::IRenderEngineHost& GetRenderEngineHost()
{
    static RenderEngineHost host;
    return host;
}
} // namespace xray::engine
