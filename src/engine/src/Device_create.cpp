#include "stdafx.h"
#include "DevToolsHost.h"
#include "Include/xrRender/DrawUtils.h"
#include "Render.h"
#include "cdb/xrXRC.h"
#include "render/IRenderFrontend.hpp"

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
    xray::render::IRenderFrontend* frontend = xray::engine::Runtime().render_frontend;
    xray::render::IRenderBackend* backend = frontend ? frontend->GetBackend() : nullptr;
    const bool null_backend = (m_platform && m_platform->GetBackend() == xray::platform::Backend::Null) ||
                              (backend && backend->GetKind() == xray::render::RenderBackendKind::Null);

    IRender* render = xray::engine::Runtime().render;
    if (render)
        render->Create(m_sdlWnd, dwWidth, dwHeight, fWidth_2, fHeight_2);
    if (backend && !backend->IsCreated())
    {
        xray::render::RenderInitDesc desc;
        desc.width = dwWidth ? dwWidth : 1280u;
        desc.height = dwHeight ? dwHeight : 720u;
        backend->Create(desc);
    }

    Memory.mem_compact();
    b_is_Ready = true;

    SetupStates();
    if (render)
    {
        if (null_backend)
        {
            render->OnDeviceCreate(nullptr);
        }
        else
        {
            string_path fname;
            FS.update_path(fname, "$game_data$", "shaders.xr");
            render->OnDeviceCreate(fname);
            if (xray::engine::Runtime().render_factory)
                Statistic->OnDeviceCreate();
        }
    }
    m_devtools->OnDeviceCreate(); // renderer ImGui backend (or NullImGuiRender when headless)
    dwFrame = 0;
}
