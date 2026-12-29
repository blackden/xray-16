#include "stdafx.h"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <string_view>

#include "Render.h"
#include "DevToolsHost.h"

#include "xrCore/FS_impl.h"
#include "xrCore/Threading/ParallelFor.hpp"
#include "xrCore/Threading/TaskManager.hpp"

#include "XR_IOConsole.h"
#include "xr_input.h"

#include "IGame_Level.h"
#include "IGame_Persistent.h"
#include "ILoadingScreen.h"

#include "xrScriptEngine/script_space.hpp"

#include "platform/DisplayMath.hpp"
#include "render/IRenderFrontend.hpp"

#include <SDL3/SDL.h>

CLoadScreenRenderer load_screen_renderer;

bool g_bRendering = false;

bool g_bBenchmark = false;
string512 g_sBenchmarkName;

int ps_fps_limit = 501;
int ps_fps_limit_in_menu = 60;
int ps_mt_job_system = 1;

bool g_bLoaded = false;
ref_light precache_light = 0;

using namespace xray;

namespace
{
struct ScopedFramePhase
{
    std::atomic<CRenderDevice::FramePhase>& phase;
    CRenderDevice::FramePhase prev;

    ScopedFramePhase(std::atomic<CRenderDevice::FramePhase>& target, CRenderDevice::FramePhase next) noexcept
        : phase(target), prev(target.exchange(next, std::memory_order_acq_rel))
    {
    }
    ~ScopedFramePhase() noexcept { phase.store(prev, std::memory_order_release); }
};

// Lid sleep keeps the app focused: the main window is only occluded, then exposed again.
bool s_mainWindowOccluded = false;

bool HasThrottleExclusionToken(pcstr cmdline) noexcept
{
    if (!cmdline || !cmdline[0])
        return false;

    std::string_view sv(cmdline);
    size_t pos = 0;
    std::string_view prev;
    while (pos < sv.size())
    {
        while (pos < sv.size() && std::isspace(static_cast<unsigned char>(sv[pos])))
            ++pos;
        if (pos >= sv.size())
            break;
        size_t end = pos;
        while (end < sv.size() && !std::isspace(static_cast<unsigned char>(sv[end])))
            ++end;
        const std::string_view tok = sv.substr(pos, end - pos);
        if (tok == "-qa_headless" || tok == "-qa" || tok == "-golden")
            return true;
        if (prev == "-platform" && tok == "null")
            return true;
        prev = tok;
        pos = end;
    }
    return false;
}

xray::render::IRenderBackend* ActiveRenderBackend()
{
    const xray::render::IRenderFrontend* frontend = xray::engine::GetEngine().GetContext().render_frontend;
    return frontend ? frontend->GetBackend() : nullptr;
}

// Re-check the render context after sleep/wake or a stint in the background (#168): a context
// the driver dropped meanwhile is rebuilt by a device reset instead of rendering black.
// A context that a reset cannot bring back is reported once, not reset again on every
// focus/expose event: s_wakeResetBudget is restored only by a successful validation.
constexpr int WakeResetAttempts = 2;
int s_wakeResetBudget = WakeResetAttempts;
bool s_wakeValidationActive = false;

void ValidateRenderContextAfterWake(CRenderDevice& device)
{
    xray::render::IRenderBackend* backend = ActiveRenderBackend();
    if (!backend || !backend->IsCreated() || s_wakeValidationActive)
        return; // the reset below can raise window events that land here again

    s_wakeValidationActive = true;
    bool usable = backend->ValidateContextAfterWake();
    while (!usable && s_wakeResetBudget > 0 && backend->IsCreated())
    {
        --s_wakeResetBudget;
        Msg("! Render: %s context is not usable after wake, resetting the device", backend->GetName());
        device.Reset();
        usable = backend->IsCreated() && backend->ValidateContextAfterWake();
    }
    if (usable)
        s_wakeResetBudget = WakeResetAttempts;
    else if (s_wakeResetBudget == 0)
    {
        Msg("! Render: %s context could not be recovered after wake, not resetting again", backend->GetName());
        s_wakeResetBudget = -1; // reported once
    }
    s_wakeValidationActive = false;
}
} // namespace

CRenderDevice::CRenderDevice() : m_devtools(std::make_unique<engine::DevToolsHost>())
{
    Timer.Start();
}

CRenderDevice::~CRenderDevice() = default;

bool CRenderDevice::editor_mode() const
{
    return m_devtools->is_shown();
}

ImGuiContext* CRenderDevice::GetImGuiContext() const
{
    return m_devtools->GetImGuiContext();
}

bool CRenderDevice::RenderBegin()
{
    ZoneScoped;

    if (!xray::engine::Runtime().render) // headless `renderer_null`: nothing to draw into
        return false;

    switch (xray::engine::Runtime().render->GetDeviceState())
    {
    case DeviceState::Normal:
        break;
    case DeviceState::Lost:
        // If the device was lost, do not render until we get it back
        Sleep(33);
        return false;

    case DeviceState::NeedReset:
        // Check if the device is ready to be reset
        Reset();
        return false;

    default:
        R_ASSERT(0);
    }
    xray::engine::Runtime().render->Begin();
    g_bRendering = true;

    return true;
}

void CRenderDevice::Clear()
{
    xray::engine::Runtime().render->Clear();
}

void CRenderDevice::RenderEnd(void)
{
    ZoneScoped;
    if (dwPrecacheFrame)
    {
        xray::engine::Runtime().sound->set_master_volume(0.f);
        dwPrecacheFrame--;
        if (!dwPrecacheFrame)
        {
            xray::engine::Runtime().render->updateGamma();
            if (precache_light)
            {
                precache_light->set_active(false);
                precache_light.destroy();
            }
            xray::engine::Runtime().sound->set_master_volume(1.f);
            xray::engine::Runtime().render->ResourcesDestroyNecessaryTextures();
            Memory.mem_compact();
            Msg("* MEMORY USAGE: %d K", Memory.mem_usage() / 1024);
            Msg("* End of synchronization A[%d] R[%d]", b_is_Active, b_is_Ready);
            if (g_pGamePersistent)
                g_pGamePersistent->EmitLoadStatsIfPending();
            FIND_CHUNK_COUNTER_FLUSH();
            const bool headless = m_platform && m_platform->GetBackend() == xray::platform::Backend::Null;
            if (!headless && g_pGamePersistent->GameType() == 1 && !psDeviceFlags.test(rsAlwaysActive)) // haCk
            {
                if (m_window && !m_window->HasInputFocus())
                    Pause(true, true, true, "application start");
            }
        }
    }
    // end scene
    g_bRendering = false;
    xray::engine::Runtime().render->End();

    vCameraPositionSaved = vCameraPosition;
    vCameraDirectionSaved = vCameraDirection;
    vCameraTopSaved = vCameraTop;
    vCameraRightSaved = vCameraRight;

    mFullTransformSaved = mFullTransform;
    mViewSaved = mView;
    mProjectSaved = mProject;
}

void CRenderDevice::PreCache(u32 amount, bool wait_user_input)
{
    if (m_platform && m_platform->GetBackend() == xray::platform::Backend::Null)
        wait_user_input = false;
    if (xray::engine::Runtime().render->GetForceGPU_REF())
        amount = 0;

    dwPrecacheFrame = dwPrecacheTotal = amount;
    if (amount && !precache_light && xray::engine::GetGameLevel() && g_loading_events.empty())
    {
        precache_light = xray::engine::Runtime().render->light_create();
        precache_light->set_shadow(false);
        precache_light->set_position(vCameraPosition);
        precache_light->set_color(255, 255, 255);
        precache_light->set_range(5.0f);
        precache_light->set_active(true);
    }
    if (amount && !load_screen_renderer.IsActive())
    {
        load_screen_renderer.Start(wait_user_input);
    }
}

void CRenderDevice::CalcFrameStats()
{
    stats.RenderTotal.FrameEnd();
    do
    {
        // calc FPS & TPS
        if (fTimeDeltaReal <= EPS_S)
            break;
        const float fps = 1.f / fTimeDeltaReal;
        // if (Engine.External.tune_enabled) vtune.update (fps);
        constexpr float fOne = 0.3f;
        constexpr float fInv = 1.0f - fOne;
        stats.fFPS = fInv * stats.fFPS + fOne * fps;
        if (stats.RenderTotal.result > EPS_S)
        {
            const u32 renderedPolys = xray::engine::Runtime().render->GetCacheStatPolys();
            stats.fTPS = fInv * stats.fTPS + fOne * float(renderedPolys) / (stats.RenderTotal.result * 1000.f);
            stats.fRFPS = fInv * stats.fRFPS + fOne * 1000.f / stats.RenderTotal.result;
        }
    } while (false);
    stats.RenderTotal.FrameStart();
}

xr_list<LOADING_EVENT> g_loading_events;

bool CRenderDevice::BeforeFrame()
{
    ZoneScoped;

    if (!b_is_Ready)
    {
        Sleep(100);
        return false;
    }

    if (psDeviceFlags.test(rsStatistic))
        g_bEnableStatGather = true; // XXX: why not use either rsStatistic or g_bEnableStatGather?
    else
        g_bEnableStatGather = false;

    if (!g_loading_events.empty())
    {
        if (g_loading_events.front()())
            g_loading_events.pop_front();
        g_pGamePersistent->LoadDraw();
        return false;
    }

    return true;
}

void CRenderDevice::OnCameraUpdated()
{
    if (m_last_camera_frame == dwFrame)
        return;

    ZoneScoped;

    // Precache
    if (dwPrecacheFrame)
    {
        const float factor = float(dwPrecacheFrame) / float(dwPrecacheTotal);
        const float angle = PI_MUL_2 * factor;
        vCameraDirection.set(_sin(angle), 0, _cos(angle));
        vCameraDirection.normalize();
        vCameraTop.set(0, 1, 0);
        vCameraRight.crossproduct(vCameraTop, vCameraDirection);
        mView.build_camera_dir(vCameraPosition, vCameraDirection, vCameraTop);
    }

    // Matrices
    mInvView.invert(mView);
    mFullTransform.mul(mProject, mView);
    mInvFullTransform.invert_44(mFullTransform);
    if (IRender* render = xray::engine::Runtime().render) // none for `renderer_null`
    {
        render->OnCameraUpdated();
        render->SetCacheXform(mView, mProject);
    }

    m_last_camera_frame = dwFrame;
}

void CRenderDevice::DoRender()
{
    ZoneScoped;

    const auto renderStart = std::chrono::steady_clock::now();
    CStatTimer renderTotalReal;
    renderTotalReal.FrameStart();
    renderTotalReal.Begin();
    if (b_is_Active && RenderBegin())
    {
        {
            ZoneScopedN("Render process");
            seqRender.Process(); // all rendering is done here
        }

        CalcFrameStats();
        Statistic->Show();

        // Dev tools draw data (built by DevToolsHost::EndFrame in FrameMove), then viewports.
        m_devtools->RenderDrawData(true);

        RenderEnd(); // Present goes here
    }
    else
    {
        m_devtools->RenderDrawData(false);
    }
    renderTotalReal.End();
    renderTotalReal.FrameEnd();
    stats.RenderTotal.accum = renderTotalReal.accum;
    m_last_render_total_ms =
        std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - renderStart).count();
}

bool CRenderDevice::IsBackgroundThrottleExcluded(pcstr cmdline, bool is_null_platform) noexcept
{
    return is_null_platform || HasThrottleExclusionToken(cmdline);
}

u64 CRenderDevice::ComputeEffectiveFramePeriodNs(int fps_limit, int fps_limit_menu, bool paused, bool has_level,
                                                 bool vsync, u64 display_refresh_period_ns) noexcept
{
    const int active_cap = (paused || !has_level) ? fps_limit_menu : fps_limit;
    const u64 fps_cap_period_ns =
        (active_cap > 0 && active_cap < 501) ? (1'000'000'000ULL / static_cast<u64>(active_cap)) : 0ULL;

    if (!vsync)
        return fps_cap_period_ns;

    const u64 display_period_ns = (display_refresh_period_ns > 0) ? display_refresh_period_ns : kDefaultRefreshPeriodNs;
    return std::max(fps_cap_period_ns, display_period_ns);
}

u64 CRenderDevice::ComputeFrameSlackNs(u64 effective_period_ns, u64 last_work_ns) noexcept
{
    return (effective_period_ns > last_work_ns) ? (effective_period_ns - last_work_ns) : 0ULL;
}

u64 CRenderDevice::GetDisplayRefreshPeriodNs() const noexcept
{
    if (m_platform && m_platform->GetBackend() == xray::platform::Backend::Null)
        return kDefaultRefreshPeriodNs;

    const SDL_DisplayID did = m_displayId ? m_displayId : SDL_GetPrimaryDisplay();
    if (did != 0)
    {
        if (const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(did); mode && mode->refresh_rate > 0.0f)
        {
            const double period = 1'000'000'000.0 / static_cast<double>(mode->refresh_rate);
            if (period > 0.0)
                return static_cast<u64>(period);
        }
    }
    return kDefaultRefreshPeriodNs;
}

void CRenderDevice::ProcessFrame()
{
    ZoneScoped;

    if (!BeforeFrame())
        return;

    const auto frameStart = std::chrono::steady_clock::now();
    const bool has_level = xray::engine::GetGameLevel() != nullptr;
    const bool is_null_platform = m_platform && m_platform->GetBackend() == xray::platform::Backend::Null;
    const bool throttle_excluded = IsBackgroundThrottleExcluded(Core.Params, is_null_platform);
    const bool is_minimized_or_occluded = m_window && (m_window->IsMinimized() || s_mainWindowOccluded);
    const bool throttle_5hz = !throttle_excluded && dwPrecacheFrame == 0 && is_minimized_or_occluded;

    FrameMove();

    OnCameraUpdated();

    xr_vector<fastdelegate::FastDelegate0<>> parallelBatch;
    {
        std::scoped_lock<std::mutex> lock{m_seq_parallel_lock};
        parallelBatch.swap(seqParallel);
    }

    auto runSeqParallel = [this, &parallelBatch]
    {
        ZoneScopedN("ProcessParallelSequence");
        for (u32 pit = 0; pit < parallelBatch.size(); pit++)
            parallelBatch[pit]();
        seqFrameMT.Process();
    };

    if (throttle_5hz)
    {
        ScopedFramePhase phase_guard{m_frame_phase, FramePhase::Phase3Parallel};
        runSeqParallel();
    }
    else
    {
        ScopedFramePhase phase_guard{m_frame_phase, FramePhase::Phase3Parallel};
        if (IsMtJobSystemEnabled())
        {
            const auto& processSeqParallel = TaskScheduler->AddTask(runSeqParallel);

            DoRender();

            TaskScheduler->Wait(processSeqParallel);
        }
        else
        {
            runSeqParallel();
            DoRender();
        }
    }

    const auto workEnd = std::chrono::steady_clock::now();
    const u64 workNs = static_cast<u64>(
        std::max<std::int64_t>(0, std::chrono::duration_cast<std::chrono::nanoseconds>(workEnd - frameStart).count()));

    const bool paused = Paused();
    const u64 displayRefreshNs = GetDisplayRefreshPeriodNs();
    const u64 effectivePeriodNs = ComputeEffectiveFramePeriodNs(ps_fps_limit, ps_fps_limit_in_menu, paused, has_level,
                                                                psDeviceFlags.test(rsVSync), displayRefreshNs);
    m_lastFrameSlackNs.store(throttle_5hz ? 0ULL : ComputeFrameSlackNs(effectivePeriodNs, workNs),
                             std::memory_order_relaxed);

    const int activeCap = (paused || !has_level) ? ps_fps_limit_in_menu : ps_fps_limit;
    const u64 capPeriodNs =
        (activeCap > 0 && activeCap < 501) ? (1'000'000'000ULL / static_cast<u64>(activeCap)) : 0ULL;
    const u64 targetFrameNs = throttle_5hz ? kBackgroundThrottlePeriodNs : capPeriodNs;

    if (targetFrameNs > workNs)
    {
        if (throttle_5hz)
        {
            const auto deadline = frameStart + std::chrono::nanoseconds(targetFrameNs);
            while (true)
            {
                const auto now = std::chrono::steady_clock::now();
                if (now >= deadline)
                    break;
                const u64 remaining =
                    static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(deadline - now).count());
                const u64 slice = std::min(remaining, kBackgroundSleepSliceNs);
                SDL_DelayPrecise(slice);
                SDL_PumpEvents();
                if (!m_window || (!m_window->IsMinimized() && !s_mainWindowOccluded) ||
                    SDL_HasEvent(SDL_EVENT_WINDOW_EXPOSED) || SDL_HasEvent(SDL_EVENT_WINDOW_RESTORED) ||
                    SDL_HasEvent(SDL_EVENT_WINDOW_FOCUS_GAINED) || SDL_HasEvent(SDL_EVENT_QUIT) ||
                    SDL_HasEvent(SDL_EVENT_TERMINATING))
                {
                    break;
                }
            }
        }
        else
        {
            SDL_DelayPrecise(targetFrameNs - workNs);
        }
    }
    else if (!b_is_Active && !is_null_platform)
    {
        SDL_DelayPrecise(1'000'000ULL);
    }
}

void CRenderDevice::ProcessEvent(const SDL_Event& event)
{
    ZoneScoped;

    // SDL3: every display / window sub-event is its own event type
    // (SDL_DISPLAYEVENT / SDL_WINDOWEVENT + sub-type are gone).
    switch (event.type)
    {
    case SDL_EVENT_DISPLAY_ORIENTATION:
    case SDL_EVENT_DISPLAY_ADDED:
    case SDL_EVENT_DISPLAY_REMOVED:
    {
        // Re-read the list, then re-point the monitor index at our display (indices shift
        // on hot-plug); if our display went away, fall back to the primary one.
        const bool ours = m_displayId != 0 && event.display.displayID == m_displayId;
        const bool oursRemoved = ours && event.type == SDL_EVENT_DISPLAY_REMOVED;
        CleanupVideoModes();
        FillVideoModes();
        if (m_displayId != 0)
            psDeviceMode.Monitor = xray::sdl3::DisplayIndexOf(oursRemoved ? SDL_GetPrimaryDisplay() : m_displayId);
        if (ours && event.type != SDL_EVENT_DISPLAY_ADDED)
            Reset();
        else // the render targets keep their size: a window change comes back as RESIZED
            UpdateWindowProps(false);
        break;
    }

    case SDL_EVENT_WINDOW_OCCLUDED:
        if (IsMainWindowEventId(event.window.windowID))
            s_mainWindowOccluded = true;
        break;

    case SDL_EVENT_WINDOW_EXPOSED:
        if (s_mainWindowOccluded && IsMainWindowEventId(event.window.windowID))
        {
            s_mainWindowOccluded = false;
            ValidateRenderContextAfterWake(*this);
        }
        break;

    case SDL_EVENT_WINDOW_MOVED:
    case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
    case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
    case SDL_EVENT_WINDOW_RESIZED:
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
    case SDL_EVENT_WINDOW_RESTORED:
    case SDL_EVENT_WINDOW_MAXIMIZED:
    case SDL_EVENT_WINDOW_ENTER_FULLSCREEN:
    case SDL_EVENT_WINDOW_LEAVE_FULLSCREEN:
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
    {
        // The main window first, on its own: builds without IMGUI_ENABLE_VIEWPORTS have no
        // ImGui viewport for it, and looking one up first dropped every main-window resize,
        // move, display change and close (#212, #116, #48).
        if (IsMainWindowEventId(event.window.windowID))
            OnMainWindowEvent(event);
        // Secondary ImGui viewport windows: DevToolsHost::ProcessEvent below.
        break;
    }
    } // switch (event.type)

    m_devtools->ProcessEvent(event);
}

bool CRenderDevice::IsMainWindowEvent(const SDL_Window* window) const noexcept
{
    return xray::platform::IsMainWindow(m_sdlWnd, window);
}

bool CRenderDevice::IsMainWindowEventId(Uint32 windowId) const noexcept
{
    return m_sdlWnd && xray::platform::IsMainWindowId(SDL_GetWindowID(m_sdlWnd), windowId);
}

void CRenderDevice::OnMainWindowEvent(const SDL_Event& event)
{
    switch (event.type)
    {
    case SDL_EVENT_WINDOW_MOVED:
        UpdateWindowRects();
        break;

    case SDL_EVENT_WINDOW_DISPLAY_CHANGED: // SDL3: data1 is an SDL_DisplayID
        m_displayId = static_cast<SDL_DisplayID>(event.window.data1);
        psDeviceMode.Monitor = xray::sdl3::DisplayIndexOf(m_displayId);
        UpdateWindowRects();
        ReconcileWindowSize();
        break;

    // SDL3 merged SDL2 RESIZED / SIZE_CHANGED: fires for user and programmatic resizes. A
    // mode switch queues several; only the one matching the current size is acted on, so a
    // stale intermediate size cannot overwrite a restored `vid_mode` (#213 "No" rollback).
    case SDL_EVENT_WINDOW_RESIZED:
        UpdateWindowRects();
        if (event.window.data1 == m_rcWindowClient.w && event.window.data2 == m_rcWindowClient.h)
            ReconcileWindowSize();
        break;

    // Retina <-> 1x display moves, Space switches, un-minimize and title-bar zoom.
    case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
    case SDL_EVENT_WINDOW_RESTORED:
    case SDL_EVENT_WINDOW_MAXIMIZED:
        UpdateWindowRects();
        ReconcileWindowSize();
        break;

    // macOS green traffic-light button: the OS moved the window into / out of its fullscreen
    // Space. Adopt the style the OS chose, or ReconcileWindowSize() / Reset() would switch the
    // window straight back. psDeviceMode.Width/Height keep the windowed size the Space exits to.
    case SDL_EVENT_WINDOW_ENTER_FULLSCREEN:
        if (b_is_Ready && FullscreenIsSpace() &&
            m_fullscreenSpaceState != xray::platform::FullscreenSpaceState::Leaving)
        {
            m_fullscreenSpaceState = xray::platform::FullscreenSpaceState::Active;
            if (psDeviceMode.WindowStyle == rsWindowed || psDeviceMode.WindowStyle == rsWindowedBorderless)
                psDeviceMode.WindowStyle = rsFullscreen;
            UpdateWindowRects();
            ReconcileWindowSize();
        }
        break;

    case SDL_EVENT_WINDOW_LEAVE_FULLSCREEN:
        if (b_is_Ready && FullscreenIsSpace())
        {
            const bool wasLeaving = m_fullscreenSpaceState == xray::platform::FullscreenSpaceState::Leaving;
            m_fullscreenSpaceState = xray::platform::FullscreenSpaceState::Windowed;
            if (!wasLeaving &&
                (psDeviceMode.WindowStyle == rsFullscreen || psDeviceMode.WindowStyle == rsFullscreenBorderless))
                psDeviceMode.WindowStyle = rsWindowed;
            UpdateWindowRects();
            ReconcileWindowSize();
        }
        break;

    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        xray::engine::GetEngine().Event.Defer("KERNEL:disconnect");
        xray::engine::GetEngine().Event.Defer("KERNEL:quit");
        break;
    }
}

void CRenderDevice::ReconcileWindowSize()
{
    if (!b_is_Ready || !m_window || m_window->IsMinimized())
        return;

    // Two units: the window in logical points, the render targets in drawable pixels.
    const int w = m_rcWindowClient.w;
    const int h = m_rcWindowClient.h;
    if (w <= 0 || h <= 0)
        return;
    int pxW = 0, pxH = 0;
    if (!GetDrawableSize(pxW, pxH))
        return;
    const bool fullscreenStyle =
        psDeviceMode.WindowStyle == rsFullscreen || psDeviceMode.WindowStyle == rsFullscreenBorderless;
    xray::platform::SpaceReconcileDecision space{};
    if (FullscreenIsSpace())
    {
        space = xray::platform::ReconcileFullscreenSpace(m_fullscreenSpaceState, fullscreenStyle,
                                                         m_window->GetMode() != xray::platform::WindowMode::Windowed);
        m_fullscreenSpaceState = space.next_state;
    }
    const auto targetRender = xray::platform::ResolveRenderTargetSize(
        fullscreenStyle, {psDeviceMode.Width, psDeviceMode.Height}, {static_cast<u32>(pxW), static_cast<u32>(pxH)});
    const bool renderMatches = dwWidth == targetRender.width && dwHeight == targetRender.height;

    switch (psDeviceMode.WindowStyle)
    {
    case rsWindowed:
    case rsWindowedBorderless:
        // The window already sits in the fullscreen Space (its RESIZED came before
        // ENTER_FULLSCREEN in this pump): adopt the Space and keep the windowed size.
        if (FullscreenIsSpace() && space.adopt_fullscreen_from_os)
        {
            psDeviceMode.WindowStyle = rsFullscreen;
            break;
        }
        // Still animating out of a fullscreen Space: keep the saved windowed size intact.
        if (FullscreenIsSpace() && m_fullscreenSpaceState == xray::platform::FullscreenSpaceState::Leaving)
            return;
        // A user / OS resize (points) is the new windowed resolution; a Retina <-> 1x move
        // changes only the drawable.
        if (psDeviceMode.Width == static_cast<u32>(w) && psDeviceMode.Height == static_cast<u32>(h) && renderMatches)
            return;
        psDeviceMode.Width = w;
        psDeviceMode.Height = h;
        break;

    case rsFullscreen:
    case rsFullscreenBorderless:
        // The window already left the fullscreen Space (its RESIZED came before
        // LEAVE_FULLSCREEN in this pump): go windowed, Reset() restores the saved size.
        if (FullscreenIsSpace() && space.adopt_windowed_from_os)
        {
            psDeviceMode.WindowStyle = rsWindowed;
            break;
        }
        // Exclusive fullscreen and macOS fullscreen Spaces honor `vid_mode` as the render target
        // size while Present blits to the full Space/swapchain drawable.
        if (FullscreenIsSpace() && m_fullscreenSpaceState == xray::platform::FullscreenSpaceState::Entering)
            return;
        if (renderMatches)
            return;
        break;

    default:
        return;
    }

    Reset();
}

void CRenderDevice::Run()
{
    ZoneScoped;

    g_bLoaded = false;
    Log("Starting engine...");

    // Startup timers and calculate timer delta
    dwTimeGlobal = 0;
    Timer_MM_Delta = 0;
    {
        const u32 time_mm = CPU::GetTicks();
        while (CPU::GetTicks() == time_mm)
            ; // wait for next tick
        const u32 time_system = CPU::GetTicks();
        const u32 time_local = TimerAsync();
        Timer_MM_Delta = time_system - time_local;
    }

    if ((m_platform && m_platform->GetBackend() == xray::platform::Backend::Null) || !m_sdlWnd)
    {
        b_is_Active = true;
        b_is_InFocus = true;
        return;
    }

    const bool startFullscreenSpace = FullscreenIsSpace() && (psDeviceMode.WindowStyle == rsFullscreen ||
                                                              psDeviceMode.WindowStyle == rsFullscreenBorderless);
    if (startFullscreenSpace)
    {
        // AppKit -[NSWindow toggleFullScreen:] requires a visible window.
        m_window->Show();
        // Window state only: the render targets from Create() keep their size.
        UpdateWindowProps(false);
    }
    else
    {
        m_window->Hide(); // workaround for SDL bug
        // Window state only: the render targets from Create() keep their size.
        UpdateWindowProps(false);
        m_window->Show();
    }
    m_window->Raise();
    SDL_SyncWindow(m_sdlWnd);
    SDL_PumpEvents();
    UpdateWindowRects();
    int pxW = 0, pxH = 0;
    GetDrawableSize(pxW, pxH);
    Msg("* Window/GL sync: mode=%ux%u style=%u client_pt=%dx%d drawable_px=%dx%d dw=%ux%u", psDeviceMode.Width,
        psDeviceMode.Height, psDeviceMode.WindowStyle, m_rcWindowClient.w, m_rcWindowClient.h, pxW, pxH, dwWidth,
        dwHeight);
}

void CRenderDevice::Shutdown()
{
    ZoneScoped;
    seqAppEnd.Process();
}

u32 app_inactive_time = 0;
u32 app_inactive_time_start = 0;

void CRenderDevice::FrameMove()
{
    ZoneScoped;
    ScopedFramePhase phase_guard{m_frame_phase, FramePhase::Phase2Main};

    dwFrame++;
    Core.dwFrame = dwFrame;
    dwTimeContinual = TimerMM.GetElapsed_ms() - app_inactive_time;

    fTimeDeltaReal = Timer.GetElapsed_sec();
    if (!_valid(fTimeDeltaReal))
        fTimeDeltaReal = EPS_S + EPS_S;
    Timer.Start(); // previous frame

    if (psDeviceFlags.test(rsConstantFPS))
    {
        // 20ms = 50fps
        // fTimeDelta = 0.020f;
        // fTimeGlobal += 0.020f;
        // dwTimeDelta = 20;
        // dwTimeGlobal += 20;
        // 33ms = 30fps
        fTimeDelta = 0.033f;
        fTimeGlobal += 0.033f;
        dwTimeDelta = 33;
        dwTimeGlobal += 33;
    }
    else
    {
        if (Paused())
            fTimeDelta = 0.0f;
        else
        {
            fTimeDelta =
                0.1f * fTimeDelta + 0.9f * fTimeDeltaReal; // smooth random system activity - worst case ~7% error
            clamp(fTimeDelta, EPS_S + EPS_S, .1f);         // limit to 10fps minimum
        }
        fTimeGlobal = TimerGlobal.GetElapsed_sec();
        const u32 _old_global = dwTimeGlobal;
        dwTimeGlobal = TimerGlobal.GetElapsed_ms();
        dwTimeDelta = dwTimeGlobal - _old_global;
    }
    // Dev tools frame: ImGui works in logical window points and renders onto the swapchain
    // drawable (which may differ from dwWidth x dwHeight when fullscreen honors `vid_mode`).
    {
        const int logicalW = m_rcWindowClient.w > 0 ? m_rcWindowClient.w : static_cast<int>(dwWidth);
        const int logicalH = m_rcWindowClient.h > 0 ? m_rcWindowClient.h : static_cast<int>(dwHeight);
        int swapW = 0, swapH = 0;
        const float framebufferScale = (m_rcWindowClient.w > 0 && GetDrawableSize(swapW, swapH))
                                           ? platform::ComputeFramebufferScale(swapW, m_rcWindowClient.w)
                                           : 1.0f;
        m_devtools->BeginFrame(fTimeDeltaReal, logicalW, logicalH, framebufferScale);
    }

    // Frame move
    const auto frameMoveStart = std::chrono::steady_clock::now();
    stats.EngineTotal.FrameStart();
    stats.EngineTotal.Begin();
    // TODO: HACK to test loading screen.
    // if(!g_bLoaded)

    seqFrame.Process();

    FlushPhase1ReadJobs();

    g_bLoaded = true;
    // else
    // seqFrame.Process(rp_Frame);
    stats.EngineTotal.End();
    stats.EngineTotal.FrameEnd();
    m_last_frame_move_ms =
        std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - frameMoveStart).count();

    m_devtools->EndFrame(); // ImGui::Render + secondary viewport update; drawn in DoRender
}

bool bShowPauseString = true;

void CRenderDevice::Pause(bool bOn, bool bTimer, bool bSound, [[maybe_unused]] pcstr reason)
{
    static int snd_emitters_ = -1;
    if (g_bBenchmark)
        return;

    if (bOn)
    {
        if (!Paused())
        {
            if (editor_mode())
                bShowPauseString = false;
#ifdef DEBUG
            else if (xr_strcmp(reason, "li_pause_key_no_clip") == 0)
                bShowPauseString = false;
#endif
            else
                bShowPauseString = true;
        }
        if (bTimer && (!g_pGamePersistent || g_pGamePersistent->CanBePaused()))
        {
            g_pauseMngr().Pause(true);
#ifdef DEBUG
            if (xr_strcmp(reason, "li_pause_key_no_clip") == 0)
                TimerGlobal.Pause(false);
#endif
        }
        if (bSound && xray::engine::Runtime().sound)
            snd_emitters_ = xray::engine::Runtime().sound->pause_emitters(true);
    }
    else
    {
        if (bTimer && g_pauseMngr().Paused())
        {
            fTimeDelta = EPS_S + EPS_S;
            g_pauseMngr().Pause(false);
        }
        if (bSound)
        {
            if (snd_emitters_ > 0) // avoid crash
                snd_emitters_ = xray::engine::Runtime().sound->pause_emitters(false);
            else
            {
#ifdef DEBUG
                Log("GEnv.Sound->pause_emitters underflow");
#endif
            }
        }
    }
}

bool CRenderDevice::Paused()
{
    return g_pauseMngr().Paused();
}

void CRenderDevice::OnWindowActivate(SDL_Window* window, bool activated)
{
    ZoneScoped;

    if (m_devtools->IsActiveState())
    {
        if (!IsMainWindowEvent(window))
        {
            if (activated)
                m_devtools->OnAppActivate();
            else
                m_devtools->OnAppDeactivate();
        }
        return;
    }

    // SHOWN / RESTORED arrive before the window has keyboard focus (Cmd-Tab, Spaces): the grab
    // waits until it has focus and, in a window, until a title-bar drag is over (#34, #99).
    if (activated)
        xray::engine::GetInput()->GrabInputWhenReady();
    else
        xray::engine::GetInput()->GrabInput(false);

    b_is_Active = activated || psDeviceFlags.test(rsAlwaysActive);

    if (activated != b_is_InFocus)
    {
        b_is_InFocus = activated;
        // The backend left seqAppActivate/seqAppDeactivate with the L2 split: CHW restores
        // or minimizes its own window here (#99, #116, #48).
        xray::render::IRenderBackend* backend = ActiveRenderBackend();
        if (b_is_InFocus)
        {
            TaskScheduler->Pause(false);
            if (backend)
                backend->OnAppActivate();
            seqAppActivate.Process();
            ValidateRenderContextAfterWake(*this);
            app_inactive_time += TimerMM.GetElapsed_ms() - app_inactive_time_start;
        }
        else
        {
            app_inactive_time_start = TimerMM.GetElapsed_ms();
            seqAppDeactivate.Process();
            if (backend)
                backend->OnAppDeactivate();
            if (!b_is_Active)
                TaskScheduler->Pause(true);
        }
    }
}

void CRenderDevice::time_factor(const float time_factor)
{
    Timer.time_factor(time_factor);
    TimerGlobal.time_factor(time_factor);
    if (!strstr(Core.Params, "-sound_constant_speed"))
        psSoundTimeFactor = time_factor; //--#SM+#--
}

void CRenderDevice::AddSeqFrame(pureFrame* f, bool mt)
{
    if (mt)
        seqFrameMT.Add(f, REG_PRIORITY_HIGH);
    else
        seqFrame.Add(f, REG_PRIORITY_LOW);
}

void CRenderDevice::RemoveSeqFrame(pureFrame* f)
{
    seqFrameMT.Remove(f);
    seqFrame.Remove(f);
}

bool CRenderDevice::IsMtJobSystemEnabled() const noexcept
{
    return ps_mt_job_system != 0;
}

void CRenderDevice::FlushPhase1ReadJobs()
{
    xr_vector<fastdelegate::FastDelegate0<>> batch;
    {
        std::scoped_lock<std::mutex> lock{m_phase1_read_lock};
        if (seqPhase1Read.empty())
            return;
        batch.swap(seqPhase1Read);
    }

    ScopedFramePhase phase_guard{m_frame_phase, FramePhase::Phase1Read};

    if (IsMtJobSystemEnabled() && batch.size() >= 8 && TaskScheduler && TaskScheduler->GetWorkersCount() > 1)
    {
        xr_parallel_for(TaskRange<u32>(0, static_cast<u32>(batch.size()), 1),
                        [&batch](const TaskRange<u32>& range)
                        {
                            for (u32 i = range.begin(); i != range.end(); ++i)
                                batch[i]();
                        });
    }
    else
    {
        for (auto& job : batch)
            job();
    }
}

void CRenderDevice::script_register(lua_State* luaState)
{
    using namespace luabind;
    module(
        luaState)[(class_<CRenderDevice>("render_device")
                       .def_readonly("width", &CRenderDevice::dwWidth)
                       .def_readonly("height", &CRenderDevice::dwHeight)
                       .def_readonly("time_delta", &CRenderDevice::dwTimeDelta)
                       .def_readonly("f_time_delta", &CRenderDevice::fTimeDelta)
                       .def_readonly("cam_pos", &CRenderDevice::vCameraPosition)
                       .def_readonly("cam_dir", &CRenderDevice::vCameraDirection)
                       .def_readonly("cam_top", &CRenderDevice::vCameraTop)
                       .def_readonly("cam_right", &CRenderDevice::vCameraRight)
                       //			.def_readonly("view",					&CRenderDevice::mView)
                       //			.def_readonly("projection",				&CRenderDevice::mProject)
                       //			.def_readonly("full_transform",			&CRenderDevice::mFullTransform)
                       .def_readonly("fov", &CRenderDevice::fFOV)
                       .def_readonly("aspect_ratio", &CRenderDevice::fASPECT)
                       .def_readonly("precache_frame", &CRenderDevice::dwPrecacheFrame)
                       .def_readonly("frame", &CRenderDevice::dwFrame)
                       .def(
                           "time_global", +[](const CRenderDevice* self) { return (self->dwTimeGlobal); })
                       .def(
                           "engine_total_ms", +[](const CRenderDevice* self) { return self->m_last_frame_move_ms; })
                       .def(
                           "render_total_ms", +[](const CRenderDevice* self) { return self->m_last_render_total_ms; })
                       .def(
                           "is_paused", +[](CRenderDevice* device) { return device->Paused(); })
                       .def(
                           "pause", +[](CRenderDevice* device, bool b)
                                    { device->Pause(b, TRUE, FALSE, "set_device_paused_script"); }),

                   def(
                       "app_ready", +[]() { return g_pGamePersistent->IsLoaded(); }),
                   def(
                       "device", +[]() { return &xray::engine::GetDevice(); }),
                   def(
                       "time_global", +[]() { return xray::engine::GetDevice().dwTimeGlobal; }),
                   def("time_global_async", +[]() { return xray::engine::GetDevice().TimerAsync_MMT(); }))];
};

void CLoadScreenRenderer::Start(bool b_user_input)
{
    xray::engine::GetDevice().seqFrame.Add(this, 0);
    xray::engine::GetDevice().seqRender.Add(this, 0);
    m_registered = true;
    m_need_user_input = b_user_input;

    g_pGamePersistent->ShowLoadingScreen(true);
    g_pGamePersistent->LoadBegin();
}

void CLoadScreenRenderer::Stop()
{
    if (!m_registered)
        return;
    xray::engine::GetDevice().seqFrame.Remove(this);
    xray::engine::GetDevice().seqRender.Remove(this);

    m_registered = false;
    m_need_user_input = false;

    g_pGamePersistent->ShowLoadingScreen(false);
    g_pGamePersistent->LoadEnd();
}

void CLoadScreenRenderer::OnFrame()
{
    g_pGamePersistent->LoadStage(false);
}

void CLoadScreenRenderer::OnRender()
{
    if (!g_pGamePersistent)
        return;
    g_pGamePersistent->load_draw_internal();
    if (g_pGamePersistent->m_pLoadingScreen && g_pGamePersistent->m_pLoadingScreen->IsShown() &&
        g_pGamePersistent->CurrentDisplayedProgressPct() >= 100)
    {
        g_pGamePersistent->MarkFinalLoadingFrameDrawn();
    }
}
