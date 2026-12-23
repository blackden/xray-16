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

#include "editor_base.h"
#include "Include/xrRender/FactoryPtr.h"
#include "Render.h"

#include "xrScriptEngine/ScriptExporter.hpp"

#include "platform/IPlatform.hpp"

#include <SDL3/SDL.h>

#include <memory>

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

constexpr float VIEWPORT_NEAR = 0.2f;
constexpr float HUD_VIEWPORT_NEAR = 0.05f;

class CRenderDevice : public IWindowHandler
{
public:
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

public:
    // Main window backend handle (`m_window->GetNativeHandle()`), for legacy SDL3 callers until M3.
    SDL_Window* m_sdlWnd{};

    // Engine flow-control
    u32 dwFrame{};
    u32 dwPrecacheFrame{};
    u32 dwPrecacheTotal{};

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
        GEnv.Render->SetCacheXform(mView, mProject);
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

    CRenderDevice() { Timer.Start(); }

    void Pause(bool bOn, bool bTimer, bool bSound, pcstr reason);
    bool Paused();

public:
    // Scene control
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
    // ImGui display size / framebuffer scale from dwWidth x dwHeight and m_rcWindowClient.
    void UpdateImGuiDisplay();
    void SelectResolution(bool windowed, bool updateRenderSize = true);

    void Initialize();

    void SetPlatform(xray::platform::IPlatform* platform) { m_platform = platform; }
    [[nodiscard]] xray::platform::IPlatform* GetPlatform() const { return m_platform; }
    [[nodiscard]] xray::platform::IWindow* GetWindow() const { return m_window.get(); }

    // Hardware gamma ramp through the platform backend; false when unsupported.
    bool SetGammaRamp(const u16* red, const u16* green, const u16* blue, int size) const;
    [[nodiscard]] pcstr GetPlatformLastError() const;

    void InitializeImGui();
    void DestroyImGui();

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
    Event PresentationFinished = nullptr;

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

    ICF void remove_from_seq_parallel(const fastdelegate::FastDelegate0<>& delegate)
    {
        xr_vector<fastdelegate::FastDelegate0<>>::iterator I =
            std::find(seqParallel.begin(), seqParallel.end(), delegate);
        if (I != seqParallel.end())
            seqParallel.erase(I);
    }

private:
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
    [[nodiscard]]
    auto& editor()
    {
        return m_editor;
    }

    [[nodiscard]]
    auto editor_mode() const
    {
        return m_editor.is_shown();
    }

    [[nodiscard]]
    auto GetImGuiContext() const
    {
        return m_imgui_context;
    }

public:
    struct ImGuiViewportData
    {
        SDL_Window* Window;
        bool WindowOwned;

        ImGuiViewportData(SDL_Window* window) : Window(window), WindowOwned(false) {}

        ImGuiViewportData(ImVec2 pos, ImVec2 size, SDL_WindowFlags flags)
        {
            Window = SDL_CreateWindow("ImGui Viewport (no title yet)", (int)size.x, (int)size.y, flags);
            if (Window)
                SDL_SetWindowPosition(Window, (int)pos.x, (int)pos.y);
            WindowOwned = true;
        }

        ~ImGuiViewportData()
        {
            if (Window && WindowOwned)
            {
                SDL_DestroyWindow(Window);
            }
        }
    };

private:
    xray::editor::ide m_editor;

    ImGuiContext* m_imgui_context{};
    IImGuiRender* m_imgui_render{};

private:
    DECLARE_SCRIPT_REGISTER_FUNCTION();
};

extern CRenderDevice Device;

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

class CDeviceResetNotifier : public pureDeviceReset
{
public:
    CDeviceResetNotifier(const int prio = REG_PRIORITY_NORMAL) { Device.seqDeviceReset.Add(this, prio); }
    virtual ~CDeviceResetNotifier() { Device.seqDeviceReset.Remove(this); }
};

class CUIResetNotifier : public pureUIReset
{
public:
    CUIResetNotifier(const int uiResetPrio = REG_PRIORITY_NORMAL) { Device.seqUIReset.Add(this, uiResetPrio); }

    virtual ~CUIResetNotifier() { Device.seqUIReset.Remove(this); }
};

#endif
