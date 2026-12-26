// Engine.cpp: implementation of the CEngine class.
//
//////////////////////////////////////////////////////////////////////

#include "stdafx.h"
#include "Engine.h"

#include "XR_IOConsole.h"
#include "xr_ioc_cmd.h"

#include "render/IRenderFrontend.hpp"
#include "PhysicsHost.h"
#include "UIHost.h"

#include <cctype>
#include <cstring>

struct SoundProcessor final : public pureFrame
{
    void OnFrame() override
    {
        const CRenderDevice& device = xray::engine::GetDevice();
        xray::engine::Runtime().sound->update(device.vCameraPosition, device.vCameraDirection, device.vCameraTop,
                                              device.vCameraRight);
    }
} g_sound_processor;

struct SoundRenderer final : public pureFrame
{
    void OnFrame() override { xray::engine::Runtime().sound->render(); }
} g_sound_renderer;

namespace xray::engine
{
void EngineContext::ClearRender() noexcept
{
    render = nullptr;
    render_factory = nullptr;
    debug_render = nullptr;
    draw_utils = nullptr;
    ui_render = nullptr;
}

void EngineContext::ClearGame() noexcept
{
    script_engine = nullptr;
    ui = nullptr;
}

void EngineContext::ClearSound() noexcept
{
    sound = nullptr;
    audio = nullptr;
}

void EngineContext::ClearServices() noexcept
{
    ClearRender();
    ClearGame();
    ClearSound();
    render_frontend = nullptr;
    physics = nullptr;
    devtools = nullptr;
    events = nullptr;
    console = nullptr;
}
} // namespace xray::engine

void CEngineSound::Select(xray::audio::AudioBackend backend)
{
    R_ASSERT2(!m_audio, "CEngineSound::Select: audio backend is already selected");
    m_audio = xray::audio::CreateAudio(backend);
    Msg("* AUDIO: backend %s", xray::audio::BackendName(backend));
}

void CEngineSound::CreateDevicesList()
{
    ZoneScoped;
    if (m_audio)
        m_audio->EnumerateDevices();
}

void CEngineSound::Create()
{
    ZoneScoped;
    if (!m_audio)
        return;
    m_audio->Initialize();
    // #169: say it once, loudly, when the player will not hear what the level was mixed for.
    const std::string banner = xray::audio::DescribeDegradation(m_audio->GetBackend(), m_audio->GetCapabilities());
    if (!banner.empty())
        Msg("%s", banner.c_str());
}

void CEngineSound::Destroy()
{
    ZoneScoped;
    if (m_audio)
        m_audio->Shutdown();
    m_audio.reset();
}

bool CEngineSound::IsSoundEnabled() const
{
    return m_audio && m_audio->IsSoundEnabled();
}

const xr_vector<xr_token>& CEngineSound::GetDevicesList() const
{
    static const xr_vector<xr_token> none{{nullptr, -1}};
    return m_audio ? m_audio->GetDevicesList() : none;
}

CEngine::CEngine(xray::engine::EngineContext& context) : m_context(context) {}
CEngine::~CEngine() {}

namespace
{
bool ParseRendererCliToken(pcstr params, string64& outToken)
{
    outToken[0] = '\0';
    if (!params)
        return false;

    constexpr pcstr flag = "-renderer";
    constexpr size_t flagLen = 9;
    for (pcstr p = strstr(params, flag); p; p = strstr(p + 1, flag))
    {
        const bool leftOk = (p == params) || std::isspace(static_cast<unsigned char>(p[-1]));
        if (!leftOk)
            continue;
        if (!std::isspace(static_cast<unsigned char>(p[flagLen])))
            continue;

        pcstr tokenStart = p + flagLen;
        while (*tokenStart && std::isspace(static_cast<unsigned char>(*tokenStart)))
            ++tokenStart;
        if (*tokenStart == '\0' || *tokenStart == '-')
            continue;

        pcstr tokenEnd = tokenStart;
        while (*tokenEnd && !std::isspace(static_cast<unsigned char>(*tokenEnd)))
            ++tokenEnd;

        const size_t len = static_cast<size_t>(tokenEnd - tokenStart);
        if (len > 0 && len < sizeof(outToken))
        {
            std::memcpy(outToken, tokenStart, len);
            outToken[len] = '\0';
            return true;
        }
    }
    return false;
}
} // namespace

void CheckAndSetupRenderer()
{
    string64 rendererToken{};
    if (ParseRendererCliToken(Core.Params, rendererToken))
    {
        string128 cmd;
        xr_sprintf(cmd, "renderer %s", rendererToken);
        xray::engine::GetConsole()->Execute(cmd);
        renderer_allow_override = false;
    }
    else if (strstr(Core.Params, "-rgl"))
    {
        xray::engine::GetConsole()->Execute("renderer renderer_rgl");
        renderer_allow_override = false;
    }
    else if (strstr(Core.Params, "-r4"))
    {
        xray::engine::GetConsole()->Execute("renderer renderer_r4");
        renderer_allow_override = false;
    }
    else if (strstr(Core.Params, "-r3"))
    {
        xray::engine::GetConsole()->Execute("renderer renderer_r3");
        renderer_allow_override = false;
    }
    else if (strstr(Core.Params, "-r2.5"))
    {
        xray::engine::GetConsole()->Execute("renderer renderer_r2.5");
        renderer_allow_override = false;
    }
    else if (strstr(Core.Params, "-r2a"))
    {
        xray::engine::GetConsole()->Execute("renderer renderer_r2a");
        renderer_allow_override = false;
    }
    else if (strstr(Core.Params, "-r2"))
    {
        xray::engine::GetConsole()->Execute("renderer renderer_r2");
        renderer_allow_override = false;
    }
    else if (strstr(Core.Params, "-r1"))
    {
        xray::engine::GetConsole()->Execute("renderer renderer_r1");
        renderer_allow_override = false;
    }
    else
    {
        renderer_allow_override = true;
        CCC_LoadCFG_custom cmd("renderer ");
        cmd.Execute(xray::engine::GetConsole()->ConfigFile);
    }
}

void CEngine::Initialize(GameModule* game, std::span<RendererModule* const> modules)
{
    ZoneScoped;

    eQuit = Event.Handler_Attach("KERNEL:quit", this);

    // Published before External.Initialize(): SelectRenderer() binds the renderer's backend.
    m_renderFrontend = xray::render::CreateRenderFrontend();
    m_context.render_frontend = m_renderFrontend.get();

    // Highest regular seqFrame slot: CEngine::OnFrame() ticks the render frontend before the
    // rest of the frame sequence, where the renderer's own pureFrame (REG_PRIORITY_HIGH +
    // 0x12345678) used to run — nothing registers between the two priorities.
    CRenderDevice& device = *m_context.device;
    device.seqFrame.Add(this, REG_PRIORITY_HIGH + 1000);

    device.seqFrame.Add(&g_sound_processor, REG_PRIORITY_NORMAL - 1000); // Place it after Level update
    device.seqFrameMT.Add(&g_sound_renderer);

    External.CreateRendererList(modules);
    CheckAndSetupRenderer();

    // L2 physics host (M3.5 #37): before the game module can create a physics world.
    xray::engine::InstallPhysicsHost(m_context);
    // L2 ui_core host (M3.5 #37): before the game module creates UICore.
    xray::engine::InstallUIHost(m_context);

    External.BindContext(&m_context);
    External.Initialize(game); // renderer SetupEnv syncs the render services into m_context
    Sheduler.Initialize();
}

void CEngine::Destroy()
{
    ZoneScoped;

    Sheduler.Destroy();
    External.Destroy(); // unbinds the backend from the frontend, drops render pointers
    Event._destroy();

    Event.Handler_Detach(eQuit, this);

    CRenderDevice& device = *m_context.device;
    device.seqFrameMT.Remove(&g_sound_renderer);
    device.seqFrame.Remove(&g_sound_processor);
    device.seqFrame.Remove(this);

    xray::engine::RemoveUIHost(m_context);
    xray::engine::RemovePhysicsHost(m_context);

    // L2/L3 pointers go last; CApplication drops the L1 ones after this. No re-sync from the
    // legacy table here: renderer ClearEnv() is not called, so it still holds render pointers.
    m_context.ClearServices();
    if (m_renderFrontend)
        m_renderFrontend->BindBackend(nullptr); // already unbound by External.Destroy()
    m_renderFrontend.reset();
}

void CEngine::OnEvent(EVENT E, u64 P1, u64 P2)
{
    if (E == eQuit)
    {
        if (const auto input = m_context.engine_input)
            input->GrabInput(false);

        if (auto platform = m_context.platform)
            platform->RequestQuit(); // CApplication::Run exits on QuitRequested()
    }
}

void CEngine::OnFrame()
{
    // Renderer per-frame CPU work first (deferred model deletes: CRender::OnFrame() ->
    // Models->DeleteQueue()), in the order the old renderer pureFrame had.
    if (m_renderFrontend)
        m_renderFrontend->TickFrame();
    Event.OnFrame();
}
