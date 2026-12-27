#include "stdafx.h"

#include "xrCore/xr_token.h"
#include "xr_input.h"

#include "platform/DisplayMath.hpp"

#include <cstring>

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
    // SDL3: float Hz; macOS built-in panels may report 0 -> 60, 59.94 -> 60, 120 stays (#221).
    return xray::platform::NormalizeRefreshRate(mode.refresh_rate);
}
} // namespace xray::sdl3

namespace
{
xray::platform::DisplayMode ToPlatformMode(const SDL_DisplayMode& mode)
{
    return {mode.w, mode.h, mode.refresh_rate, mode.pixel_density};
}

bool IsHeadlessVideoDriver()
{
    const char* driver = SDL_GetCurrentVideoDriver();
    return driver && (std::strcmp(driver, "offscreen") == 0 || std::strcmp(driver, "dummy") == 0);
}

void FillResolutionsForMonitor(const u32 monitorIndex, const SDL_DisplayID display)
{
    auto& tokens = vid_mode_token[monitorIndex];
    if (IsHeadlessVideoDriver())
    {
        const SDL_DisplayMode* fallback = SDL_GetDesktopDisplayMode(display);
        if (!fallback)
            fallback = SDL_GetCurrentDisplayMode(display);
        R_ASSERT3(fallback != nullptr, "Failed to find display modes", SDL_GetError());

        string256 buf;
        xr_sprintf(buf, sizeof(buf), "%ux%u (%dHz)", fallback->w, fallback->h, xray::sdl3::RefreshRateOf(*fallback));
        tokens.emplace_back(xr_strdup(buf), 0);
        tokens.emplace_back(nullptr, -1);
        return;
    }

    int modeCount = 0;
    SDL_DisplayMode** modes = SDL_GetFullscreenDisplayModes(display, &modeCount);
    R_ASSERT3(modes && modeCount > 0, "Failed to find display modes", SDL_GetError());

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
// ImGui monitors come from `IPlatform::GetDisplays()` through the dev tools host (M3.6 #38).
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
}

void CRenderDevice::SetWindowDraggable(bool draggable)
{
    // Only draggable if resizable too
    const bool windowed = psDeviceMode.WindowStyle == rsWindowed || psDeviceMode.WindowStyle == rsWindowedBorderless;
    const bool resizable = SDL_GetWindowFlags(m_sdlWnd) & SDL_WINDOW_RESIZABLE;
    m_allowWindowDrag = draggable && windowed && resizable;

    SDL_SetWindowOpacity(m_sdlWnd, m_allowWindowDrag ? 0.95f : 1.0f);
}

bool CRenderDevice::FullscreenIsSpace() const
{
    return m_platform && xray::platform::WindowPolicyFor(m_platform->GetBackend()).fullscreen_space;
}

bool CRenderDevice::GetDrawableSize(int& width, int& height) const
{
    width = height = 0;
    if (!m_window)
        return false;
    m_window->GetSizeInPixels(width, height);
    return width > 0 && height > 0;
}

void CRenderDevice::UpdateWindowProps(const bool updateRenderSize /*= true*/)
{
    ZoneScoped;
    using xray::platform::WindowMode;

    const bool windowed = psDeviceMode.WindowStyle != rsFullscreen;
    // macOS: rsFullscreen is the native Cocoa fullscreen Space, never an exclusive mode switch.
    const bool fullscreenSpace = FullscreenIsSpace();
    SelectResolution(windowed, updateRenderSize);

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

    // Desktop-sized styles: fullscreen-borderless, and fullscreen where it is a Space. Sized to
    // the desktop mode (logical points) only while still windowed: a fullscreen window sizes itself.
    const bool desktopSized = psDeviceMode.WindowStyle == rsFullscreenBorderless || (!windowed && fullscreenSpace);
    if (!desktopSized)
        m_window->SetSize(psDeviceMode.Width, psDeviceMode.Height);
    else if (m_window->GetMode() == WindowMode::Windowed &&
             m_fullscreenSpaceState != xray::platform::FullscreenSpaceState::Entering)
    {
        if (const SDL_DisplayMode* current = SDL_GetCurrentDisplayMode(display))
            m_window->SetSize(current->w, current->h);
    }

    bool setModeExecuted = false;
    bool setModeSucceeded = true;
    bool commandSpace = false;

    if (windowed)
    {
        const bool drawBorders = psDeviceMode.WindowStyle == rsWindowed;
        const bool useDesktopFullscreen = b_is_Ready && psDeviceMode.WindowStyle == rsFullscreenBorderless;
        const bool alreadyMatchingTransition =
            fullscreenSpace &&
            ((useDesktopFullscreen && m_fullscreenSpaceState == xray::platform::FullscreenSpaceState::Entering) ||
             (!useDesktopFullscreen && m_fullscreenSpaceState == xray::platform::FullscreenSpaceState::Leaving));

        m_window->SetBordered(drawBorders);
        // macOS stays resizable: a non-resizable window drops Cocoa's FullScreenPrimary
        // collection behaviour (FullScreenNone), and the Space can no longer be entered.
        m_window->SetResizable(fullscreenSpace || !useDesktopFullscreen);
        if (!alreadyMatchingTransition)
        {
            setModeExecuted = b_is_Ready;
            commandSpace = useDesktopFullscreen;
            const bool modeOk = m_window->SetMode(useDesktopFullscreen ? WindowMode::Borderless : WindowMode::Windowed);
            if (b_is_Ready)
                setModeSucceeded = modeOk;
        }
    }
    else if (b_is_Ready && fullscreenSpace)
    {
        // macOS (legacy-gl parity): desktop fullscreen in its own Space —
        // SDL_SetWindowFullscreenMode(nullptr) + SDL_SetWindowFullscreen(true). An exclusive
        // CGDisplayMode switch froze the display at 2560x1600 (#27). The title bar stays (Cocoa
        // hides it in the Space) and the window stays resizable (FullScreenPrimary).
        m_window->SetBordered(true);
        m_window->SetResizable(true);
        if (m_fullscreenSpaceState != xray::platform::FullscreenSpaceState::Entering)
        {
            setModeExecuted = true;
            commandSpace = true;
            setModeSucceeded = m_window->SetMode(WindowMode::Borderless);
            if (!setModeSucceeded)
                Msg("! Failed to enter the fullscreen Space: %s", SDL_GetError());
        }
    }
    else if (b_is_Ready)
    {
        m_window->SetResizable(false);

        xray::platform::DisplayMode mode;
        mode.width = static_cast<int>(psDeviceMode.Width);
        mode.height = static_cast<int>(psDeviceMode.Height);
        mode.refresh_rate = static_cast<float>(psDeviceMode.RefreshRate);
        mode.pixel_density = 0.0f; // native: the desktop density (Retina 2x), not the 1x duplicate
        if (!m_window->SetMode(WindowMode::Fullscreen, &mode))
            Msg("! Failed to switch to fullscreen %ux%u: %s", psDeviceMode.Width, psDeviceMode.Height, SDL_GetError());
    }

    SDL_SyncWindow(m_sdlWnd); // SDL3 applies window state asynchronously
    SDL_PumpEvents();
    UpdateWindowRects();
    if (fullscreenSpace && setModeExecuted)
    {
        m_fullscreenSpaceState = xray::platform::AdvanceSpaceStateOnCommand(m_fullscreenSpaceState, commandSpace,
                                                                            m_window->GetMode() != WindowMode::Windowed,
                                                                            setModeExecuted, setModeSucceeded);
    }

    // Fullscreen modes honor `vid_mode` (present hardware-blits to the Space/swapchain drawable);
    // windowed modes track the drawable directly (Retina 2x).
    if (updateRenderSize)
    {
        int pxW = 0, pxH = 0;
        const bool hasDrawable = GetDrawableSize(pxW, pxH);
        const bool fullscreenStyle =
            psDeviceMode.WindowStyle == rsFullscreen || psDeviceMode.WindowStyle == rsFullscreenBorderless;
        const xray::platform::RenderTargetSize drawable =
            hasDrawable ? xray::platform::RenderTargetSize{static_cast<u32>(pxW), static_cast<u32>(pxH)}
                        : xray::platform::RenderTargetSize{};
        const auto rtSize = xray::platform::ResolveRenderTargetSize(
            fullscreenStyle, {psDeviceMode.Width, psDeviceMode.Height}, drawable);
        if (rtSize.width > 0 && rtSize.height > 0)
        {
            dwWidth = rtSize.width;
            dwHeight = rtSize.height;
        }
    }
    // ImGui display size / framebuffer scale: computed per frame in FrameMove (DevToolsHost).
}

void CRenderDevice::UpdateWindowRects()
{
    if (!m_window)
        return;

    // Logical points (what SDL3 mouse events report); the drawable may be larger (Retina).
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

void CRenderDevice::SelectResolution(const bool windowed, const bool updateRenderSize /*= true*/)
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
    // A fullscreen Space (macOS) always takes the desktop resolution: no `vid_mode` snapping, and
    // psDeviceMode.Width/Height keep the windowed size the Space exits to.
    else if (!windowed && !FullscreenIsSpace()) // check if safe for fullscreen
    {
        string256 buf;
        xr_sprintf(buf, "%ux%u (%dHz)", psDeviceMode.Width, psDeviceMode.Height, psDeviceMode.RefreshRate);

        const auto& modes = vid_mode_token[psDeviceMode.Monitor];
        const auto it = std::find_if(modes.begin(), modes.end(), [&buf](const xr_token& token)
                                     { return token.name && xr_strcmp(token.name, buf) == 0; });

        if (it == modes.end()) // not found
        {
            // Closest mode by size, then by refresh rate (#221: "1920x1080 (120Hz)" must not land
            // on 60 Hz), then by pixel density; fallback: the desktop mode.
            xray::platform::DisplayMode target;
            target.width = static_cast<int>(psDeviceMode.Width);
            target.height = static_cast<int>(psDeviceMode.Height);
            target.refresh_rate = static_cast<float>(psDeviceMode.RefreshRate);
            target.pixel_density = 0.0f; // native unless the desktop says otherwise
            const SDL_DisplayMode* current = SDL_GetCurrentDisplayMode(display);
            const SDL_DisplayMode* desktop = SDL_GetDesktopDisplayMode(display);
            if (target.refresh_rate < 1.0f && current) // 0 Hz = keep the desktop rate
                target.refresh_rate = current->refresh_rate;
            if (desktop && desktop->pixel_density > 0.0f)
                target.pixel_density = desktop->pixel_density;

            xr_vector<xray::platform::DisplayMode> candidates;
            if (!IsHeadlessVideoDriver())
            {
                int count = 0;
                SDL_DisplayMode** sdlModes = SDL_GetFullscreenDisplayModes(display, &count);
                for (int i = 0; sdlModes && i < count; ++i)
                {
                    if (xray::platform::fullscreen_includes_high_density || sdlModes[i]->pixel_density <= 1.0f)
                        candidates.push_back(ToPlatformMode(*sdlModes[i]));
                }
                SDL_free(sdlModes);
            }

            xray::platform::DisplayMode closest;
            if (const int best = xray::platform::SelectClosestDisplayMode(candidates, target); best >= 0)
                closest = candidates[static_cast<size_t>(best)];
            else if (current)
                closest = ToPlatformMode(*current);
            else if (desktop)
                closest = ToPlatformMode(*desktop);

            if (closest.width > 0 && closest.height > 0)
            {
                psDeviceMode.Width = closest.width;
                psDeviceMode.Height = closest.height;
                psDeviceMode.RefreshRate = xray::platform::NormalizeRefreshRate(closest.refresh_rate);
            }
        }
    }

    // Windowed sizes are logical points and must fit the display's usable area (menu bar, Dock
    // and the window's own borders excluded): macOS silently shrinks a larger window, and the
    // render size then disagreed with it (2560x1600 on a 1440x900-point Air). `null` has no
    // display (its window never reaches here: CApplication refuses it). Only the windowed styles:
    // fullscreen-borderless (windowed here too) is desktop-sized and keeps the saved size.
    const bool hasDisplay = m_platform && m_platform->GetBackend() != xray::platform::Backend::Null;
    const bool windowedStyle =
        psDeviceMode.WindowStyle == rsWindowed || psDeviceMode.WindowStyle == rsWindowedBorderless;
    if (windowedStyle && hasDisplay)
    {
        SDL_Rect usable{};
        if (SDL_GetDisplayUsableBounds(display, &usable))
        {
            int top = 0, left = 0, bottom = 0, right = 0;
            if (psDeviceMode.WindowStyle == rsWindowed && m_sdlWnd)
                SDL_GetWindowBordersSize(m_sdlWnd, &top, &left, &bottom, &right);
            const xray::platform::WindowSize requested{static_cast<int>(psDeviceMode.Width),
                                                       static_cast<int>(psDeviceMode.Height)};
            const auto clamped =
                xray::platform::ClampWindowSizeToBounds(requested, {usable.w - left - right, usable.h - top - bottom});
            if (clamped.width != requested.width || clamped.height != requested.height)
            {
                Msg("* Window %dx%d pt exceeds the usable area of display %u (%dx%d pt, borders %d/%d/%d/%d): "
                    "clamped to %dx%d pt",
                    requested.width, requested.height, psDeviceMode.Monitor, usable.w, usable.h, top, left, bottom,
                    right, clamped.width, clamped.height);
                psDeviceMode.Width = static_cast<u32>(clamped.width);
                psDeviceMode.Height = static_cast<u32>(clamped.height);
            }
        }
    }

    // Fallback render size (logical); UpdateWindowProps() replaces it with the drawable pixels.
    if (updateRenderSize)
    {
        dwWidth = psDeviceMode.Width;
        dwHeight = psDeviceMode.Height;
    }
}

void* CRenderDevice::GetApplicationWindow()
{
    return m_sdlWnd;
}

void CRenderDevice::OnErrorDialog(bool beforeDialog)
{
    const bool restore = !beforeDialog;
    const bool needUpdateInput = xray::engine::GetInput() && xray::engine::GetInput()->IsExclusiveMode();

    if (restore)
        UpdateWindowProps(false); // window state only: the render targets keep their size
    else if (m_window)
    {
        const bool ok = m_window->SetMode(xray::platform::WindowMode::Windowed);
        if (FullscreenIsSpace())
        {
            m_fullscreenSpaceState = xray::platform::AdvanceSpaceStateOnCommand(
                m_fullscreenSpaceState, false, m_window->GetMode() != xray::platform::WindowMode::Windowed, true, ok);
        }
    }

    if (needUpdateInput)
        xray::engine::GetInput()->GrabInput(restore);
}

void CRenderDevice::OnFatalError()
{
    if (!m_window)
        return;

    // make it sure window will hide in any way
    const bool ok = m_window->SetMode(xray::platform::WindowMode::Windowed);
    if (FullscreenIsSpace())
    {
        m_fullscreenSpaceState = xray::platform::AdvanceSpaceStateOnCommand(
            m_fullscreenSpaceState, false, m_window->GetMode() != xray::platform::WindowMode::Windowed, true, ok);
    }
    m_window->SetAlwaysOnTop(false);
    m_window->Show();
    SDL_MinimizeWindow(m_sdlWnd);
    m_window->Hide();
}
