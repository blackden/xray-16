#include "stdafx.h"

#include "DevToolsHost.h"
#include "Render.h"
#include "xr_input.h"
#include "render/IRenderFrontend.hpp"

void CRenderDevice::Destroy()
{
    // The device dies with CApplication (M3.7 #39): error dialogs must not reach it afterwards.
    if (xrDebug::GetWindowHandler() == this)
        xrDebug::SetWindowHandler(nullptr);

    if (!b_is_Ready)
    {
        // Window must go before the platform shuts down (SDL_Quit in ~CApplication).
        m_sdlWnd = nullptr;
        m_window.reset();
        m_fullscreenSpaceState = xray::platform::FullscreenSpaceState::Windowed;
        return;
    }

    ZoneScoped;
    Log("Destroying Render...");
    b_is_Ready = false;
    xray::render::IRenderFrontend* frontend = xray::engine::Runtime().render_frontend;
    xray::render::IRenderBackend* backend = frontend ? frontend->GetBackend() : nullptr;
    const bool null_backend = backend && backend->GetKind() == xray::render::RenderBackendKind::Null;
    if (!null_backend && Statistic)
        Statistic->OnDeviceDestroy();
    if (IRender* render = xray::engine::Runtime().render)
    {
        render->level_SetNextName("");
        render->level_ClearRetainedCache();
        render->ResourcesDestroyNecessaryTextures();
        render->OnDeviceDestroy(false);
        Memory.mem_compact();
        render->Destroy();
    }
    if (backend && backend->IsCreated())
        backend->Destroy();
    seqRender.Clear();
    seqAppActivate.Clear();
    seqAppDeactivate.Clear();
    seqAppEnd.Clear();
    seqFrame.Clear();
    seqFrameMT.Clear();
    seqDeviceReset.Clear();
    {
        std::scoped_lock<std::mutex> lock{m_seq_parallel_lock};
        seqParallel.clear();
    }
    {
        std::scoped_lock<std::mutex> lock{m_phase1_read_lock};
        seqPhase1Read.clear();
    }
    xr_delete(Statistic);

    m_sdlWnd = nullptr;
    m_window.reset(); // destroys the backend window
    m_fullscreenSpaceState = xray::platform::FullscreenSpaceState::Windowed;
}

void CRenderDevice::Reset(bool precache /*= true*/)
{
    ZoneScoped;

    const auto dwWidth_before = dwWidth;
    const auto dwHeight_before = dwHeight;
    xray::engine::GetInput()->GrabInput(false);

    const auto tm_start = TimerAsync();

    m_devtools->OnDeviceResetBegin();

    UpdateWindowProps();
    xray::engine::Runtime().render->Reset(m_sdlWnd, dwWidth, dwHeight, fWidth_2, fHeight_2);

    m_devtools->OnDeviceResetEnd();

    // hack: re-apply window state. The render targets now have the size above; if the window
    // settled elsewhere meanwhile (macOS Space animation), its RESIZED event resets again.
    const u32 renderWidth = dwWidth, renderHeight = dwHeight;
    UpdateWindowProps();
    dwWidth = renderWidth;
    dwHeight = renderHeight;
    // ImGui display size / framebuffer scale follow dwWidth x dwHeight on the next FrameMove.

    int pxW = 0, pxH = 0;
    GetDrawableSize(pxW, pxH);
    Msg("* Window/GL sync: mode=%ux%u style=%u client_pt=%dx%d drawable_px=%dx%d dw=%ux%u", psDeviceMode.Width,
        psDeviceMode.Height, psDeviceMode.WindowStyle, m_rcWindowClient.w, m_rcWindowClient.h, pxW, pxH, dwWidth,
        dwHeight);

    SetupStates();

    if (precache)
        PreCache(20, false);

    const auto tm_end = TimerAsync();
    Msg("*** RESET [%d ms]", tm_end - tm_start);

    // TODO: Remove this! It may hide crash
    Memory.mem_compact();

    seqDeviceReset.Process();
    if (dwWidth_before != dwWidth || dwHeight_before != dwHeight)
        seqUIReset.Process();

    // Not at once: a reset can come from a title-bar zoom while the cursor is on the title bar.
    xray::engine::GetInput()->GrabInputWhenReady();
}
