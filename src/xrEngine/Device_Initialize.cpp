#include "stdafx.h"
#include "embedded_resources_management.h"

#include "xr_input.h"
#include "GameFont.h"
#include "PerformanceAlert.hpp"

#include "platform/DisplayMath.hpp"

#include <SDL3/SDL.h>

SDL_HitTestResult SDLCALL WindowHitTest(SDL_Window* win, const SDL_Point* area, void* data);

namespace
{
// The platform layer sets focus-loss minimize and mouse auto-capture
// (`xray::platform::sdl::SdlPlatform`). SDL3 has no SDL_HINT_AUDIO_DEVICE_APP_NAME:
// the app name hint covers audio/IME/notifications.
void SetSDLSettings(pcstr title)
{
    SDL_SetHint(SDL_HINT_APP_NAME, title);
}
} // namespace

void CRenderDevice::Initialize()
{
    ZoneScoped;
    Log("Initializing Engine...");
    TimerGlobal.Start();
    TimerMM.Start();

    {
        R_ASSERT2(m_platform, "CRenderDevice::Initialize: no platform (CApplication sets it)");

        u32 renderFlags = 0;
        GEnv.Render->ObtainRequiredWindowFlags(renderFlags); // sets SDL_GL_* attributes too

        constexpr int icon = IDI_ICON_COP;
        pcstr title = "S.T.A.L.K.E.R.: Call of Pripyat";

        title = READ_IF_EXISTS(pSettingsOpenXRay, r_string_wb, "window", "title", title).c_str();

        xr_strcpy(Core.ApplicationTitle, title);
        SetSDLSettings(title);

        xray::platform::WindowDesc desc;
        desc.title = title;
        desc.width = 640;
        desc.height = 480;
        desc.display = static_cast<int>(psDeviceMode.Monitor);
        desc.opengl = (renderFlags & SDL_WINDOW_OPENGL) != 0;
        desc.resizable = true;
        desc.hidden = true;
        // macOS (`WindowPolicyFor(MacOS)`): never SDL_WINDOW_BORDERLESS — Cocoa pins such a
        // window to NSWindowCollectionBehaviorFullScreenNone for good (no fullscreen Space);
        // rsWindowedBorderless drops the border at runtime — and a Retina 2x drawable.
        // Linux keeps SDL2 parity: borderless at creation, drawable size == window size.
        const auto policy = xray::platform::WindowPolicyFor(m_platform->GetBackend());
        desc.borderless = policy.create_borderless;
        desc.high_dpi = policy.high_pixel_density;
        m_window = m_platform->CreateWindow(desc);
        R_ASSERT3(m_window, "Unable to create window", m_platform->GetLastError());

        m_sdlWnd = static_cast<SDL_Window*>(m_window->GetNativeHandle());
        if (m_sdlWnd)
        {
            SDL_SetWindowHitTest(m_sdlWnd, WindowHitTest, nullptr);
            ExtractAndSetWindowIcon(m_sdlWnd, icon);
        }
        m_window->SetMinimumSize(256, 192);
        xrDebug::SetWindowHandler(this);

        TracySetProgramName(title);
    }

#ifdef IMGUI_ENABLE_VIEWPORTS
    // Register main window handle (which is owned by the main application, not by us)
    // This is mostly for consistency, so that our code can use same logic for main and secondary viewports.
    {
        ImGuiViewport* main_viewport = ImGui::GetMainViewport();
        main_viewport->PlatformUserData = IM_NEW(ImGuiViewportData){m_sdlWnd};
        main_viewport->PlatformHandle = m_sdlWnd;
        main_viewport->PlatformHandleRaw = nullptr;
        // SDL3: native handles are window properties (SDL_syswm.h is gone).
        const SDL_PropertiesID props = SDL_GetWindowProperties(m_sdlWnd);
#if defined(XR_PLATFORM_APPLE)
        main_viewport->PlatformHandleRaw = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr);
#else
        (void)props;
#endif
    }
#endif

    seqFrame.Add(&m_editor, -5);
}

bool CRenderDevice::SetGammaRamp(const u16* red, const u16* green, const u16* blue, int size) const
{
    if (!m_platform || !m_window)
        return false;
    return m_platform->SetGammaRamp(*m_window, red, green, blue, size);
}

pcstr CRenderDevice::GetPlatformLastError() const
{
    return m_platform ? m_platform->GetLastError() : "no platform";
}

void CRenderDevice::DumpStatistics(IGameFont& font, IPerformanceAlert* alert)
{
    font.OutNext("*** ENGINE:   %2.2fms", stats.EngineTotal.result);
    font.OutNext("FPS/RFPS:     %3.1f/%3.1f", stats.fFPS, stats.fRFPS);
    font.OutNext("TPS:          %2.2f M", stats.fTPS);
    if (alert && stats.fFPS < 30)
        alert->Print(font, "FPS       < 30:   %3.1f", stats.fFPS);
}

SDL_HitTestResult SDLCALL WindowHitTest(SDL_Window* /*window*/, const SDL_Point* pArea, void* /*data*/)
{
    if (!Device.IsWindowDraggable())
        return SDL_HITTEST_NORMAL;

    SDL_Point area = *pArea; // copy
    const auto& rect = Device.m_rcWindowClient;

    // size of additional interactive area (in pixels)
    constexpr int hit = 15;
    constexpr int fix = 65535; // u32(-1)

    // Workaround for SDL bug
    if (area.x + hit >= fix && rect.w <= fix - hit)
        area.x -= fix;

    const bool leftSide = area.x <= rect.x + hit;
    const bool topSide = area.y <= rect.y + hit;
    const bool bottomSide = area.y >= rect.h - hit;
    const bool rightSide = area.x >= rect.w - hit;

    if (leftSide && topSide)
        return SDL_HITTEST_RESIZE_TOPLEFT;

    if (rightSide && topSide)
        return SDL_HITTEST_RESIZE_TOPRIGHT;

    if (rightSide && bottomSide)
        return SDL_HITTEST_RESIZE_BOTTOMRIGHT;

    if (leftSide && bottomSide)
        return SDL_HITTEST_RESIZE_BOTTOMLEFT;

    if (topSide)
        return SDL_HITTEST_RESIZE_TOP;

    if (rightSide)
        return SDL_HITTEST_RESIZE_RIGHT;

    if (bottomSide)
        return SDL_HITTEST_RESIZE_BOTTOM;

    if (leftSide)
        return SDL_HITTEST_RESIZE_LEFT;

    return SDL_HITTEST_DRAGGABLE;
}

void* CRenderDevice::GetApplicationWindowHandle() const
{
    return nullptr;
}
