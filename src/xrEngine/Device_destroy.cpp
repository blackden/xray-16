#include "stdafx.h"

#include "Render.h"
#include "xr_input.h"

void CRenderDevice::Destroy()
{
    if (!b_is_Ready)
    {
        // Window must go before the platform shuts down (SDL_Quit in ~CApplication).
        m_sdlWnd = nullptr;
        m_window.reset();
        return;
    }

    ZoneScoped;
    Log("Destroying Render...");
    b_is_Ready = false;
    Statistic->OnDeviceDestroy();
    GEnv.Render->OnDeviceDestroy(false);
    Memory.mem_compact();
    GEnv.Render->Destroy();
    seqRender.Clear();
    seqAppActivate.Clear();
    seqAppDeactivate.Clear();
    seqAppEnd.Clear();
    seqFrame.Clear();
    seqFrameMT.Clear();
    seqDeviceReset.Clear();
    seqParallel.clear();
    xr_delete(Statistic);

    m_sdlWnd = nullptr;
    m_window.reset(); // destroys the backend window
}

void CRenderDevice::Reset(bool precache /*= true*/)
{
    ZoneScoped;

    const auto dwWidth_before = dwWidth;
    const auto dwHeight_before = dwHeight;
    pInput->GrabInput(false);

    const auto tm_start = TimerAsync();

    m_imgui_render->OnDeviceResetBegin();

    UpdateWindowProps();
    GEnv.Render->Reset(m_sdlWnd, dwWidth, dwHeight, fWidth_2, fHeight_2);

    m_imgui_render->OnDeviceResetEnd();

    // hack: re-apply window state. The render targets now have the size above; if the window
    // settled elsewhere meanwhile (macOS Space animation), its RESIZED event resets again.
    const u32 renderWidth = dwWidth, renderHeight = dwHeight;
    UpdateWindowProps();
    dwWidth = renderWidth;
    dwHeight = renderHeight;
    // ImGui draws into the render targets above: its framebuffer scale must follow the restored
    // size, not the one UpdateWindowProps() just computed it from.
    UpdateImGuiDisplay();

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
    pInput->GrabInputWhenReady();
}
