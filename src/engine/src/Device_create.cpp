#include "stdafx.h"
#include "DevToolsHost.h"
#include "Include/xrRender/DrawUtils.h"
#include "Render.h"
#include "cdb/xrXRC.h"

void CRenderDevice::SetupStates()
{
    // General Render States
    mView.identity();
    mProject.identity();
    mFullTransform.identity();
    vCameraPosition.set(0, 0, 0);
    vCameraDirection.set(0, 0, 1);
    vCameraTop.set(0, 1, 0);
    vCameraRight.set(1, 0, 0);
    if (IRender* render = xray::engine::Runtime().render)
        render->SetupStates();
}

void CRenderDevice::Create()
{
    if (b_is_Ready)
        return; // prevent double call

    ZoneScoped;

    Statistic = xr_new<CStats>();
    Log("Starting RENDER device...");
#ifdef _EDITOR
    psDeviceMode.Width = dwWidth;
    psDeviceMode.Height = dwHeight;
#endif
    fFOV = 90.f;
    fASPECT = 1.f;

    UpdateWindowProps();
    // Headless boot (`-platform null -nogame`, `renderer_null`, M3.7 #39): the selected module
    // publishes no IRender, so there is no render device to create and no `shaders.xr` to load.
    IRender* render = xray::engine::Runtime().render;
    if (render)
        render->Create(m_sdlWnd, dwWidth, dwHeight, fWidth_2, fHeight_2);

    Memory.mem_compact();
    b_is_Ready = true;

    SetupStates();
    if (render)
    {
        string_path fname;
        FS.update_path(fname, "$game_data$", "shaders.xr");
        render->OnDeviceCreate(fname);
        m_devtools->OnDeviceCreate(); // renderer ImGui backend (IImGuiRender)
        if (xray::engine::Runtime().render_factory)
            Statistic->OnDeviceCreate();
    }
    dwFrame = 0;
}
