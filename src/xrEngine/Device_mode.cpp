#include "stdafx.h"

#include "xrCore/xr_token.h"
#include "xr_input.h"

xr_vector<xr_token> vid_monitor_token;
xr_map<u32, xr_vector<xr_token>> vid_mode_token;

// SDL3 addresses displays by SDL_DisplayID; `psDeviceMode.Monitor` (user.ltx `vid_monitor`)
// stays a 0-based index into SDL_GetDisplays().
namespace xray::sdl3
{
SDL_DisplayID DisplayIdAt(u32 index)
{
    int count = 0;
    SDL_DisplayID* displays = SDL_GetDisplays(&count);
    SDL_DisplayID result = SDL_GetPrimaryDisplay();
    if (displays && index < static_cast<u32>(count))
        result = displays[index];
    SDL_free(displays);
    return result;
}

u32 DisplayIndexOf(SDL_DisplayID id)
{
    int count = 0;
    SDL_DisplayID* displays = SDL_GetDisplays(&count);
    u32 result = 0;
    for (int i = 0; displays && i < count; ++i)
    {
        if (displays[i] == id)
        {
            result = static_cast<u32>(i);
            break;
        }
    }
    SDL_free(displays);
    return result;
}

int RefreshRateOf(const SDL_DisplayMode& mode)
{
    return static_cast<int>(mode.refresh_rate + 0.5f); // SDL3: float Hz
}
} // namespace xray::sdl3

namespace
{
void FillResolutionsForMonitor(const u32 monitorIndex, const SDL_DisplayID display)
{
    int modeCount = 0;
    SDL_DisplayMode** modes = SDL_GetFullscreenDisplayModes(display, &modeCount);
    R_ASSERT3(modes && modeCount > 0, "Failed to find display modes", SDL_GetError());

    auto& tokens = vid_mode_token[monitorIndex];
    // SDL3 lists modes best first; tokens go smallest first, as with SDL2.
    for (int i = modeCount - 1; i >= 0; --i)
    {
        const SDL_DisplayMode& mode = *modes[i];
        string256 buf;
        xr_sprintf(buf, sizeof(buf), "%ux%u (%dHz)", mode.w, mode.h, xray::sdl3::RefreshRateOf(mode));

        // HiDPI displays report one entry per pixel density; the token text is the key.
        const bool duplicate = std::any_of(tokens.begin(), tokens.end(), [&buf](const xr_token& token)
                                           { return token.name && xr_strcmp(token.name, buf) == 0; });
        if (!duplicate)
            tokens.emplace_back(xr_strdup(buf), i);
    }
    SDL_free(modes);

    tokens.emplace_back(nullptr, -1);
}

void FillImGuiMonitorData(const u32 monitorIndex, const SDL_DisplayID display)
{
    ImGuiPlatformIO& platform_io = ImGui::GetPlatformIO();

    ImGuiPlatformMonitor monitor;
    SDL_Rect r{};
    SDL_GetDisplayBounds(display, &r);
    monitor.MainPos = monitor.WorkPos = ImVec2((float)r.x, (float)r.y);
    monitor.MainSize = monitor.WorkSize = ImVec2((float)r.w, (float)r.h);

    if (SDL_GetDisplayUsableBounds(display, &r))
    {
        monitor.WorkPos = ImVec2((float)r.x, (float)r.y);
        monitor.WorkSize = ImVec2((float)r.w, (float)r.h);
    }

    // SDL3 dropped SDL_GetDisplayDPI; the content scale is the OS UI scale (1.0 = 96 DPI).
    if (const float scale = SDL_GetDisplayContentScale(display); scale > 0.0f)
        monitor.DpiScale = scale;

    monitor.PlatformHandle = (void*)(intptr_t)monitorIndex;
    platform_io.Monitors.push_back(monitor);
}
} // namespace

void CRenderDevice::FillVideoModes()
{
    ZoneScoped;

    // `null` has no displays and never initialised SDL video (CApplication::SelectPlatform
    // refuses it; this keeps the device safe anyway). Leave terminated, empty token lists.
    if (!m_platform || m_platform->GetBackend() == xray::platform::Backend::Null)
    {
        vid_monitor_token.emplace_back(nullptr, -1);
        vid_mode_token[0].emplace_back(nullptr, -1);
        return;
    }

    int displayCount = 0;
    SDL_DisplayID* displays = SDL_GetDisplays(&displayCount);
    R_ASSERT3(displays && displayCount > 0, "Failed to find display", SDL_GetError());

    for (int i = 0; i < displayCount; ++i)
    {
        string256 buf;
        xr_sprintf(buf, "%d. %s", i, SDL_GetDisplayName(displays[i]));
        vid_monitor_token.emplace_back(xr_strdup(buf), i);

        FillResolutionsForMonitor(static_cast<u32>(i), displays[i]);
        FillImGuiMonitorData(static_cast<u32>(i), displays[i]);
    }
    SDL_free(displays);
    vid_monitor_token.emplace_back(nullptr, -1);
}

void CRenderDevice::CleanupVideoModes()
{
    ZoneScoped;

    for (auto& [monitor_id, tokens] : vid_mode_token)
    {
        for (auto& token : tokens)
        {
            auto tokenName = const_cast<pstr>(token.name);
            xr_free(tokenName);
        }
        tokens.clear();
    }
    vid_mode_token.clear();

    for (auto& token : vid_monitor_token)
    {
        pstr tokenName = const_cast<pstr>(token.name);
        xr_free(tokenName);
    }
    vid_monitor_token.clear();

    ImGui::GetPlatformIO().Monitors.resize(0);
}

void CRenderDevice::SetWindowDraggable(bool draggable)
{
    // Only draggable if resizable too
    const bool windowed = psDeviceMode.WindowStyle == rsWindowed || psDeviceMode.WindowStyle == rsWindowedBorderless;
    const bool resizable = SDL_GetWindowFlags(Device.m_sdlWnd) & SDL_WINDOW_RESIZABLE;
    m_allowWindowDrag = draggable && windowed && resizable;

    SDL_SetWindowOpacity(Device.m_sdlWnd, m_allowWindowDrag ? 0.95f : 1.0f);
}

void CRenderDevice::UpdateWindowProps()
{
    ZoneScoped;
    using xray::platform::WindowMode;

    const bool windowed = psDeviceMode.WindowStyle != rsFullscreen;
    SelectResolution(windowed);

    const SDL_DisplayID display = xray::sdl3::DisplayIdAt(psDeviceMode.Monitor);
    m_displayId = display;

    // Changing monitor, unset fullscreen for the previous monitor
    // and move the window to the new monitor
    if (SDL_GetDisplayForWindow(m_sdlWnd) != display)
    {
        m_window->SetMode(WindowMode::Windowed);

        SDL_Rect rect{};
        SDL_GetDisplayBounds(display, &rect);
        m_window->SetPosition(rect.x, rect.y);
    }

    if (psDeviceMode.WindowStyle != rsFullscreenBorderless)
        m_window->SetSize(psDeviceMode.Width, psDeviceMode.Height);
    else if (const SDL_DisplayMode* current = SDL_GetCurrentDisplayMode(display))
        m_window->SetSize(current->w, current->h);

    if (windowed)
    {
        const bool drawBorders = psDeviceMode.WindowStyle == rsWindowed;
        const bool useDesktopFullscreen = b_is_Ready && psDeviceMode.WindowStyle == rsFullscreenBorderless;

        m_window->SetBordered(drawBorders);
        m_window->SetResizable(!useDesktopFullscreen);
        m_window->SetMode(useDesktopFullscreen ? WindowMode::Borderless : WindowMode::Windowed);
    }
    else if (b_is_Ready)
    {
        m_window->SetResizable(false);

        xray::platform::DisplayMode mode;
        mode.width = static_cast<int>(psDeviceMode.Width);
        mode.height = static_cast<int>(psDeviceMode.Height);
        mode.refresh_rate = static_cast<float>(psDeviceMode.RefreshRate);
        if (!m_window->SetMode(WindowMode::Fullscreen, &mode))
            Msg("! Failed to switch to fullscreen %ux%u: %s", psDeviceMode.Width, psDeviceMode.Height, SDL_GetError());
    }

    SDL_SyncWindow(m_sdlWnd); // SDL3 applies window state asynchronously
    SDL_PumpEvents();
    UpdateWindowRects();

    ImGuiIO& io = ImGui::GetIO();

    io.DisplaySize = {static_cast<float>(psDeviceMode.Width), static_cast<float>(psDeviceMode.Height)};
    io.DisplayFramebufferScale = ImVec2{float(dwWidth / m_rcWindowClient.w), float(dwHeight / m_rcWindowClient.h)};
}

void CRenderDevice::UpdateWindowRects()
{
    m_rcWindowClient.x = 0;
    m_rcWindowClient.y = 0;
    m_window->GetSize(m_rcWindowClient.w, m_rcWindowClient.h);

    m_window->GetPosition(m_rcWindowBounds.x, m_rcWindowBounds.y);
    m_window->GetSize(m_rcWindowBounds.w, m_rcWindowBounds.h);

    int top = 0, left = 0, bottom = 0, right = 0;
    SDL_GetWindowBordersSize(m_sdlWnd, &top, &left, &bottom, &right);
    m_rcWindowBounds.x -= left;
    m_rcWindowBounds.y -= top;
    m_rcWindowBounds.w += right;
    m_rcWindowBounds.h += bottom;
}

void CRenderDevice::SelectResolution(const bool windowed)
{
    const SDL_DisplayID display = xray::sdl3::DisplayIdAt(psDeviceMode.Monitor);

    if (psDeviceMode.Width == 0 && psDeviceMode.Height == 0 && psDeviceMode.RefreshRate == 0)
    {
        if (const SDL_DisplayMode* current = SDL_GetCurrentDisplayMode(display))
        {
            psDeviceMode.Width = current->w;
            psDeviceMode.Height = current->h;
            psDeviceMode.RefreshRate = xray::sdl3::RefreshRateOf(*current);
        }
    }
    else if (!windowed) // check if safe for fullscreen
    {
        string256 buf;
        xr_sprintf(buf, "%ux%u (%dHz)", psDeviceMode.Width, psDeviceMode.Height, psDeviceMode.RefreshRate);

        auto modes = vid_mode_token[psDeviceMode.Monitor];
        const auto it = std::find_if(modes.begin(), modes.end(), [&buf](const xr_token& token)
                                     { return token.name && xr_strcmp(token.name, buf) == 0; });

        if (it == modes.end()) // not found
        {
            // try closest or fallback to desktop mode
            SDL_DisplayMode closest{};
            const bool found = SDL_GetClosestFullscreenDisplayMode(
                display, static_cast<int>(psDeviceMode.Width), static_cast<int>(psDeviceMode.Height),
                static_cast<float>(psDeviceMode.RefreshRate), xray::platform::fullscreen_includes_high_density,
                &closest);
            if (!found)
            {
                if (const SDL_DisplayMode* current = SDL_GetCurrentDisplayMode(display))
                    closest = *current;
            }

            if (closest.w > 0 && closest.h > 0)
            {
                psDeviceMode.Width = closest.w;
                psDeviceMode.Height = closest.h;
                psDeviceMode.RefreshRate = xray::sdl3::RefreshRateOf(closest);
            }
        }
    }

    dwWidth = psDeviceMode.Width;
    dwHeight = psDeviceMode.Height;
}

void* CRenderDevice::GetApplicationWindow()
{
    return m_sdlWnd;
}

void CRenderDevice::OnErrorDialog(bool beforeDialog)
{
    const bool restore = !beforeDialog;
    const bool needUpdateInput = pInput && pInput->IsExclusiveMode();

    if (restore)
        UpdateWindowProps();
    else if (m_window)
        m_window->SetMode(xray::platform::WindowMode::Windowed);

    if (needUpdateInput)
        pInput->GrabInput(restore);
}

void CRenderDevice::OnFatalError()
{
    if (!m_window)
        return;

    // make it sure window will hide in any way
    m_window->SetMode(xray::platform::WindowMode::Windowed);
    m_window->SetAlwaysOnTop(false);
    m_window->Show();
    SDL_MinimizeWindow(m_sdlWnd);
    m_window->Hide();
}
