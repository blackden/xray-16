#pragma once
#ifndef xr_device
#define xr_device

// Note:
// ZNear - always 0.0f
// ZFar  - always 1.0f

#include "pure.h"

#include "xrCore/FTimer.h"
#include "Stats.h"
#include "xrCommon/xr_list.h"
#include "xrCore/Threading/Event.hpp"
#include "xrCore/fastdelegate.h"

#define DEVICE_RESET_PRECACHE_FRAME_COUNT 10

// Were reached through the legacy `editor_base.h`; engine and game code still expects them here.
#include "IInputReceiver.h"

#include "Include/xrRender/FactoryPtr.h"
#include "Render.h"
#include "EngineRuntime.hpp" // engine runtime access (M3.7 #39)

#include "xrScriptEngine/ScriptExporter.hpp"

#include "platform/DisplayMath.hpp"
#include "platform/IPlatform.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>

// SDL3 display helpers (Device_mode.cpp). `psDeviceMode.Monitor` is an index into
// SDL_GetDisplays(); SDL3 APIs take an SDL_DisplayID.
namespace xray::sdl3
{
SDL_DisplayID DisplayIdAt(u32 index);
u32 DisplayIndexOf(SDL_DisplayID id);
int RefreshRateOf(const SDL_DisplayMode& mode);
} // namespace xray::sdl3

// refs
class Task;
struct ImGuiContext;

namespace xray::engine
{
class DevToolsHost; // DevToolsHost.h (M3.6 #38): include it to call Device.editor()
} // namespace xray::engine

// VIEWPORT_NEAR, HUD_VIEWPORT_NEAR: Include/xrRender/DeviceFlags.h (via pure.h)

class CRenderDevice : public IWindowHandler
{
public:
    enum class FramePhase : u8
    {
        Idle = 0,
        Phase1Read,
        Phase2Main,
        Phase3Parallel
    };

    // Main objects used for creating and rendering the 3D scene
    // Real application window resolution
    SDL_Rect m_rcWindowBounds{};

    // Real game window resolution
    SDL_Rect m_rcWindowClient{};

private:
    u32 Timer_MM_Delta{};
    CTimer_paused Timer;
    CTimer_paused TimerGlobal;
    CTimer TimerMM;

    void SetupStates();

    // L1 `platform` (M2.4 #26): owned by CApplication, outlives the device.
    xray::platform::IPlatform* m_platform{};
    // Main window; owned here, created in Initialize().
    std::unique_ptr<xray::platform::IWindow> m_window;
    // Display the main window is on. SDL ids stay valid across hot-plug, while
    // `psDeviceMode.Monitor` (an index) shifts when another display is removed.
    SDL_DisplayID m_displayId{};
    // Tracks async macOS Cocoa fullscreen Space transitions across RESIZED events.
    xray::platform::FullscreenSpaceState m_fullscreenSpaceState = xray::platform::FullscreenSpaceState::Windowed;

public:
    // Main window backend handle (`m_window->GetNativeHandle()`), for legacy SDL3 callers until M3.
    SDL_Window* m_sdlWnd{};

    // Engine flow-control
    u32 dwFrame{};
    u32 m_last_camera_frame{u32(-1)};
    u32 dwPrecacheFrame{};
    u32 dwPrecacheTotal{};
    float m_last_frame_move_ms{};
    float m_last_render_total_ms{};

    // Rendering resolution
    u32 dwWidth{};
    u32 dwHeight{};

    float fWidth_2{};
    float fHeight_2{};

    bool b_is_Ready{};
    bool b_is_Active{};
    bool b_is_InFocus{};

    bool m_bNearer{};

public:
    void SetNearer(bool enabled)
    {
        if (enabled && !m_bNearer)
        {
            m_bNearer = true;
            mProject._43 -= EPS_L;
        }
        else if (!enabled && m_bNearer)
        {
            m_bNearer = false;
            mProject._43 += EPS_L;
        }
        xray::engine::Runtime().render->SetCacheXform(mView, mProject);
        // R_ASSERT(0);
        // TODO: re-implement set projection
        // RCache.set_xform_project (mProject);
    }

public:
    // Registrators
    MessageRegistry<pureRender> seqRender;
    MessageRegistry<pureAppActivate> seqAppActivate;
    MessageRegistry<pureAppDeactivate> seqAppDeactivate;
    MessageRegistry<pureAppEnd> seqAppEnd;
    MessageRegistry<pureFrame> seqFrame;
    MessageRegistry<pureFrame> seqFrameMT;
    MessageRegistry<pureDeviceReset> seqDeviceReset;
    MessageRegistry<pureUIReset> seqUIReset;
    xr_vector<fastdelegate::FastDelegate0<>> seqParallel;
    xr_vector<fastdelegate::FastDelegate0<>> seqPhase1Read;

private:
    struct RenderDeviceStatistics
    {
        CStatTimer RenderTotal;  // pureRender
        CStatTimer EngineTotal;  // pureFrame
        float fFPS, fRFPS, fTPS; // FPS, RenderFPS, TPS

        RenderDeviceStatistics()
        {
            fFPS = 30.f;
            fRFPS = 30.f;
            fTPS = 0;
        }
    };

    RenderDeviceStatistics stats;
    CStats* Statistic{};

public:
    // Engine flow-control
    float fTimeDelta{};
    float fTimeDeltaReal{};
    float fTimeGlobal{};
    u32 dwTimeDelta{};
    u32 dwTimeGlobal{};
    u32 dwTimeContinual{};

    // Cameras & projection
    Fvector vCameraPosition{};
    Fvector vCameraDirection{};
    Fvector vCameraTop{};
    Fvector vCameraRight{};

    Fmatrix mView{};
    Fmatrix mInvView{};
    Fmatrix mProject{};
    Fmatrix mFullTransform{};
    Fmatrix mInvFullTransform{};

    // Copies of corresponding members. Used for synchronization.
    Fvector vCameraPositionSaved{};
    Fvector vCameraDirectionSaved{};
    Fvector vCameraTopSaved{};
    Fvector vCameraRightSaved{};

    Fmatrix mViewSaved{};
    Fmatrix mProjectSaved{};
    Fmatrix mFullTransformSaved{};

    float fFOV{};
    float fASPECT{};

    bool m_allowWindowDrag{}; // For windowed mode
    bool IsAnselActive{};

    CRenderDevice();
    ~CRenderDevice() override;

    void Pause(bool bOn, bool bTimer, bool bSound, pcstr reason);
    bool Paused();

public:
    // Scene control
    static constexpr u64 kBackgroundThrottlePeriodNs = 200'000'000ULL; // 5 Hz
    static constexpr u64 kBackgroundSleepSliceNs = 25'000'000ULL;      // <= 25 ms wakeup slice
    static constexpr u64 kDefaultRefreshPeriodNs = 16'666'667ULL;      // 60 Hz fallback

    [[nodiscard]] static bool IsBackgroundThrottleExcluded(pcstr cmdline, bool is_null_platform) noexcept;
    [[nodiscard]] static u64 ComputeEffectiveFramePeriodNs(int fps_limit, int fps_limit_menu, bool paused,
                                                           bool has_level, bool vsync,
                                                           u64 display_refresh_period_ns) noexcept;
    [[nodiscard]] static u64 ComputeFrameSlackNs(u64 effective_period_ns, u64 last_work_ns) noexcept;

    [[nodiscard]] u64 GetFrameSlackNs() const noexcept { return m_lastFrameSlackNs.load(std::memory_order_relaxed); }
    [[nodiscard]] u64 GetDisplayRefreshPeriodNs() const noexcept;

    void ProcessFrame();

    void PreCache(u32 amount, bool wait_user_input);

    bool BeforeFrame();
    void FrameMove();

    void OnCameraUpdated();
    void DoRender();
    bool RenderBegin();
    void Clear();
    void RenderEnd();

    void overdrawBegin();
    void overdrawEnd();

    // Mode control
    IC CTimer_paused* GetTimerGlobal() { return &TimerGlobal; }
    u32 TimerAsync() { return TimerGlobal.GetElapsed_ms(); }
    u32 TimerAsync_MMT() { return TimerMM.GetElapsed_ms() + Timer_MM_Delta; }

public:
    // Creation & Destroying
    void Create();
    void Destroy();

    void Reset(bool precache = true);

    void Run();
    void Shutdown();

    void ProcessEvent(const SDL_Event& event);
    void OnWindowActivate(SDL_Window* window, bool activated);

    // Main-window event filters (#220): false while there is no main window, so
    // SDL's nullptr / id 0 for unknown or destroyed windows never match it.
    [[nodiscard]] bool IsMainWindowEvent(const SDL_Window* window) const noexcept;
    [[nodiscard]] bool IsMainWindowEventId(Uint32 windowId) const noexcept;

    // updateRenderSize: also set dwWidth x dwHeight (only right before GEnv.Render->Create /
    // Reset); elsewhere they must keep matching the render targets (HW.pFB).
    void UpdateWindowProps(bool updateRenderSize = true);
    void UpdateWindowRects();
    void SelectResolution(bool windowed, bool updateRenderSize = true);

    void Initialize();

    void SetPlatform(xray::platform::IPlatform* platform) { m_platform = platform; }
    [[nodiscard]] xray::platform::IPlatform* GetPlatform() const { return m_platform; }
    [[nodiscard]] xray::platform::IWindow* GetWindow() const { return m_window.get(); }

    // Color grading is a post-process pass in the render backend (#214), not a gamma ramp.
    [[nodiscard]] pcstr GetPlatformLastError() const;

    // Dev tools (M3.6 #38): ImGui context + platform layer over the main window. Initialize after
    // Initialize() (the window exists), Destroy before Destroy().
    void InitializeDevTools();
    void DestroyDevTools();

    void FillVideoModes();
    void CleanupVideoModes();

    const RenderDeviceStatistics& GetStats() const { return stats; }
    void DumpStatistics(class IGameFont& font, class IPerformanceAlert* alert);

    void SetWindowDraggable(bool draggable);
    bool IsWindowDraggable() const { return m_allowWindowDrag; }

    void* GetApplicationWindowHandle() const override;
    void* GetApplicationWindow() override;
    void OnErrorDialog(bool beforeDialog) override;
    void OnFatalError() override;

    void time_factor(const float time_factor);

    IC float time_factor() const
    {
        VERIFY(Timer.time_factor() == TimerGlobal.time_factor());
        return (Timer.time_factor());
    }

public:
    // Multi-threading
    static constexpr u32 MaximalWaitTime = 16; // ms

    // Usable only when called from thread, that initialized SDL
    // Calls SDL_PumpEvents() at least twice.
    static void WaitEvent(Event& event)
    {
        // Once at the beginning:
        SDL_PumpEvents();

        while (!event.Wait(MaximalWaitTime))
            SDL_PumpEvents();

        // And once in the end:
        SDL_PumpEvents();
    }

    void AddSeqFrame(pureFrame* f, bool mt);
    void RemoveSeqFrame(pureFrame* f);

    [[nodiscard]] bool IsMtJobSystemEnabled() const noexcept;

    [[nodiscard]] FramePhase GetFramePhase() const noexcept { return m_frame_phase.load(std::memory_order_acquire); }

    void AddSeqParallel(const fastdelegate::FastDelegate0<>& delegate)
    {
        std::scoped_lock<std::mutex> lock{m_seq_parallel_lock};
        seqParallel.push_back(delegate);
    }

    [[nodiscard]] bool HasSeqParallel(const fastdelegate::FastDelegate0<>& delegate) const
    {
        std::scoped_lock<std::mutex> lock{m_seq_parallel_lock};
        return std::find(seqParallel.begin(), seqParallel.end(), delegate) != seqParallel.end();
    }

    void AddPhase1ReadJob(const fastdelegate::FastDelegate0<>& delegate)
    {
        std::scoped_lock<std::mutex> lock{m_phase1_read_lock};
        seqPhase1Read.push_back(delegate);
    }

    void FlushPhase1ReadJobs();

    ICF void remove_from_seq_parallel(const fastdelegate::FastDelegate0<>& delegate)
    {
        {
            std::scoped_lock<std::mutex> lock{m_seq_parallel_lock};
            seqParallel.erase(std::remove(seqParallel.begin(), seqParallel.end(), delegate), seqParallel.end());
        }
        {
            std::scoped_lock<std::mutex> lock{m_phase1_read_lock};
            seqPhase1Read.erase(std::remove(seqPhase1Read.begin(), seqPhase1Read.end(), delegate), seqPhase1Read.end());
        }
    }

private:
    mutable std::mutex m_seq_parallel_lock;
    mutable std::mutex m_phase1_read_lock;
    std::atomic<FramePhase> m_frame_phase{FramePhase::Idle};
    std::atomic<u64> m_lastFrameSlackNs{0};

    void CalcFrameStats();

    // Main-window move / resize / display / scale events (M2.5 #27).
    void OnMainWindowEvent(const SDL_Event& event);
    // Resets the device when the window's logical size no longer matches
    // `psDeviceMode` or its drawable no longer matches dwWidth x dwHeight (title-bar
    // zoom, Spaces, display moves, OS size clamps, Retina <-> 1x moves).
    void ReconcileWindowSize();

    // Two units (#27): psDeviceMode.Width/Height and m_rcWindowClient are logical points
    // (window size, mouse, UI cursor, ImGui DisplaySize); dwWidth/dwHeight are physical
    // drawable pixels (render targets, CHW::GetSurfaceSize). False when there is no window.
    bool GetDrawableSize(int& width, int& height) const;
    // macOS: fullscreen is a desktop Space (`platform::WindowPolicy::fullscreen_space`).
    [[nodiscard]] bool FullscreenIsSpace() const;

public:
    // Engine side of the L2 dev tools service (was `xray::editor::ide`); its service is
    // `EngineContext::devtools`. Secondary ImGui viewport windows are `platform::IWindow`s
    // created through it, not raw SDL windows.
    [[nodiscard]] xray::engine::DevToolsHost& editor() const { return *m_devtools; }
    // Any dev tool window open (the legacy `ide::is_shown()`).
    [[nodiscard]] bool editor_mode() const;
    // nullptr until InitializeDevTools() / after DestroyDevTools().
    [[nodiscard]] ImGuiContext* GetImGuiContext() const;

private:
    std::unique_ptr<xray::engine::DevToolsHost> m_devtools;

private:
    DECLARE_SCRIPT_REGISTER_FUNCTION();
};

extern bool g_bBenchmark;

typedef fastdelegate::FastDelegate0<bool> LOADING_EVENT;
extern xr_list<LOADING_EVENT> g_loading_events;

class CLoadScreenRenderer : public pureFrame, public pureRender
{
public:
    void OnFrame() override;
    void OnRender() override;

    void Start(bool b_user_input);
    void Stop();

    bool IsActive() const { return m_registered; }
    bool NeedsUserInput() const { return m_need_user_input; }

private:
    bool m_registered{};
    bool m_need_user_input{};
};
extern CLoadScreenRenderer load_screen_renderer;

#endif
