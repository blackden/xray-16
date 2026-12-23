//-----------------------------------------------------------------------------
// File: x_ray.cpp
//
// Programmers:
// Oles - Oles Shishkovtsov
// AlexMX - Alexander Maksimchuk
//-----------------------------------------------------------------------------
#include "stdafx.h"

#include "x_ray.h"

#include "embedded_resources_management.h"

#include "xrCore/Threading/TaskManager.hpp"

#include "platform/Platform.hpp"

#include "DevToolsHost.h"
#include "IGame_Persistent.h"
#include "LightAnimLibrary.h"
#include "UIHost.h"
#include "XR_IOConsole.h"

// global variables
constexpr size_t MAX_WINDOW_EVENTS = 32;

CInifile* pGameIni = nullptr;

string512 g_sLaunchOnExit_params{};
string512 g_sLaunchOnExit_app{};
string_path g_sLaunchWorkingFolder{};

template <typename T>
void InitConfig(T& config, pcstr name, bool fatal = true, bool readOnly = true, bool loadAtStart = true,
                bool saveAtEnd = true, u32 sectCount = 0,
                const CInifile::allow_include_func_t& allowIncludeFunc = nullptr)
{
    string_path fname;
    FS.update_path(fname, "$game_config$", name);
    config = xr_new<CInifile>(fname, readOnly, loadAtStart, saveAtEnd, sectCount, allowIncludeFunc);

    CHECK_OR_EXIT(config->section_count() || !fatal,
                  make_string("Cannot find file %s.\nReinstalling application may fix this problem.", fname));
}

void InitSettings()
{
    ZoneScoped;

    InitConfig(pSettings, "system.ltx");
    InitConfig(pSettingsOpenXRay, "openxray.ltx", false, true, true, false);
    InitConfig(pGameIni, "game.ltx");
}

void InitConsole()
{
    ZoneScoped;

    Console = xr_new<CConsole>();

    Console->Initialize();
    xr_strcpy(Console->ConfigFile, "user.ltx");
    if (strstr(Core.Params, "-ltx "))
    {
        string64 c_name;
        sscanf(strstr(Core.Params, "-ltx ") + strlen("-ltx "), "%[^ ] ", c_name);
        xr_strcpy(Console->ConfigFile, c_name);
    }
}

void destroySettings()
{
    ZoneScoped;
    auto s = const_cast<CInifile**>(&pSettings);
    xr_delete(*s);

    auto so = const_cast<CInifile**>(&pSettingsOpenXRay);
    xr_delete(*so);

    xr_delete(pGameIni);
}

void destroyConsole()
{
    ZoneScoped;
    Console->Execute("cfg_save");
    Console->Destroy();
    xr_delete(Console);
}

void execUserScript()
{
    ZoneScoped;
    Console->Execute("default_controls");
    Console->ExecuteScript(Console->ConfigFile);
}

constexpr pcstr FRAME_MARK_APPLICATION_STARTUP = "Application startup";
constexpr pcstr FRAME_MARK_APPLICATION_SHUTDOWN = "Application shutdown";
constexpr pcstr FRAME_MARK_APPLICATION_RUN = "Application run";

std::optional<xray::platform::Backend> CApplication::SelectPlatform(pcstr commandLine)
{
    using namespace xray::platform;
    const Backend backend = SelectBackend(commandLine);
    if (backend != Backend::Null)
        return backend;

    // The renderer needs a window with a GL context; `null` has neither, and there is
    // no headless renderer or dedicated-server build yet. Stop before any init.
    std::fprintf(stderr,
                 "OpenXRay: platform backend '%s' (-platform null, -headless, -dedicated) has no display;"
                 " the engine needs a window. Use -platform %s.\n",
                 BackendName(backend), BackendName(DefaultBackend()));
    std::fflush(stderr);
    return std::nullopt;
}

CApplication::CApplication(pcstr commandLine, xray::platform::Backend backend, GameModule* game,
                           const std::array<RendererModule*, 1>& modules)
{
    TracySetProgramName("OpenXRay");
    Threading::SetCurrentThreadName("Primary thread");
    FrameMarkStart(FRAME_MARK_APPLICATION_STARTUP);

    xrDebug::Initialize(commandLine);

    // One reference each to the engine/device globals for the whole startup.
    CEngine& engine = Engine;
    CRenderDevice& device = Device;
    xray::engine::EngineContext& context = engine.GetContext();
    context.events = &engine.Event;
    {
        ZoneScopedN("Platform init");
        using namespace xray::platform;
        R_ASSERT2(backend != Backend::Null, "CApplication: 'null' backend has no display (see SelectPlatform)");
        m_platform = CreatePlatform(backend);
        R_ASSERT3(m_platform, "Platform backend is not available:", BackendName(backend));

        PlatformDesc desc;
        desc.video = backend != Backend::Null;
        desc.gamepad = desc.video && !strstr(commandLine, "-no_gamepad");
        R_ASSERT3(m_platform->Initialize(desc), "Unable to initialize platform", m_platform->GetLastError());
        m_platform->InstallCoreHooks();
        device.SetPlatform(m_platform.get());
        context.platform = m_platform.get();
        context.input = &m_platform->GetInput();
    }

    if (!strstr(commandLine, "-nosplash") && m_platform->GetBackend() != xray::platform::Backend::Null)
    {
        const bool topmost = !strstr(commandLine, "-splashnotop");
        ShowSplash(topmost);
    }

    // SDL3: text input starts disabled (SDL2 needed SDL_StopTextInput here).
    const auto& inputTask = TaskManager::AddTask(
        []
        {
            const bool captureInput = !strstr(Core.Params, "-i");
            pInput = xr_new<CInput>(captureInput);
        });

    // L2 audio: `null` for -nosound / -headless / -platform null (or a null platform), else OpenAL.
    {
        using xray::audio::AudioBackend;
        const AudioBackend audioBackend = backend == xray::platform::Backend::Null
                                              ? AudioBackend::Null
                                              : xray::audio::SelectAudioBackend(commandLine);
        engine.Sound.Select(audioBackend);
        context.audio = engine.Sound.GetAudio();
    }
    // Waited for below, before this constructor returns: the captured pointer stays valid.
    const auto& createSoundDevicesList = TaskManager::AddTask([sound = &engine.Sound] { sound->CreateDevicesList(); });

    pcstr fsltx = "-fsltx ";
    string_path fsgame = "";
    if (strstr(commandLine, fsltx))
    {
        const size_t sz = xr_strlen(fsltx);
        sscanf(strstr(commandLine, fsltx) + sz, "%[^ ] ", fsgame);
    }

    xray::vfs::RegisterCoreHooks(); // core mounts CLocatorAPI/EFS_Utils through core::VfsHooks
    Core.Initialize("OpenXRay", commandLine, true, *fsgame ? fsgame : nullptr);

    InitSettings();
    // Adjust player & computer name for Asian
    if (pSettings->line_exist("string_table", "no_native_input"))
    {
        xr_strcpy(Core.UserName, sizeof(Core.UserName), "Player");
        xr_strcpy(Core.CompName, sizeof(Core.CompName), "Computer");
    }

    device.FillVideoModes();
    TaskScheduler->Wait(inputTask);
    InitConsole();
    context.console = Console;

    engine.Initialize(game, modules); // syncs render services only (sound list task may still run)
    device.Initialize();
    context.main_window = device.GetWindow();
    // L2 dev tools (M3.6 #38): the ImGui platform layer needs the main window; the renderer's
    // ImGui backend is created later by device.Create().
    device.InitializeDevTools();
    context.devtools = &device.editor().Service();

    Console->OnDeviceInitialize();

    execUserScript();

    TaskScheduler->Wait(createSoundDevicesList);
    // The sound manager is registered by the worker task; publish it from the main thread only now.
    context.sound = context.audio->GetSoundManager();
    context.PublishSoundToLegacy();
    engine.Sound.Create();

    // ...command line for auto start
    pcstr startArgs = strstr(Core.Params, "-start ");
    if (startArgs)
        Console->Execute(startArgs + 1);
    pcstr loadArgs = strstr(Core.Params, "-load ");
    if (loadArgs)
        Console->Execute(loadArgs + 1);

    // Initialize APP
    const auto& createLightAnim = TaskScheduler->AddTask([] { LALib.OnCreate(); });

    device.Create();
    // HiDPI (#101): the UI host was installed by engine.Initialize() without a window (1x);
    // resolve `ui_scale` against the real drawable now, before UICore / CFontManager are built
    // (create_persistent / OnAppStart), so Retina text is scaled from the first frame.
    xray::engine::RefreshUIDisplayScale();
    TaskScheduler->Wait(createLightAnim);

    if (game)
    {
        m_game_module = game;
        g_pGamePersistent = game->create_persistent();
        R_ASSERT(g_pGamePersistent);
    }
    if (g_pGamePersistent)
        g_pGamePersistent->OnAppStart();
    else
        Console->Show();
    // UI core (CGamePersistent::OnAppStart); the script engine is created lazily by the
    // game AI space, so `script_engine` may lag the legacy table until the Drain step.
    context.SyncGameFromLegacy();

    FrameMarkEnd(FRAME_MARK_APPLICATION_STARTUP);
}

CApplication::~CApplication()
{
    FrameMarkStart(FRAME_MARK_APPLICATION_SHUTDOWN);

    // Reverse of startup; context pointers are dropped before their owners die.
    CEngine& engine = Engine;
    CRenderDevice& device = Device;
    xray::engine::EngineContext& context = engine.GetContext();

    context.ClearGame(); // UI core and script engine die in OnAppEnd / destroy_persistent
    if (g_pGamePersistent)
        g_pGamePersistent->OnAppEnd();

    if (m_game_module)
        m_game_module->destroy_persistent(g_pGamePersistent);

    engine.Event.Dump();

    xr_delete(pInput);
    destroySettings();

    LALib.OnDestroy();

    context.console = nullptr;
    destroyConsole();

    device.CleanupVideoModes();
    context.devtools = nullptr;
    device.DestroyDevTools(); // before device.Destroy(): viewport windows and the main window die there
    context.ClearSound();     // clears GEnv.Sound too; IAudio::Shutdown() then closes the device
    engine.Sound.Destroy();

    context.main_window = nullptr;
    device.Destroy();
    engine.Destroy(); // drops render, L2 and L3 pointers

    Core._destroy();
    {
        ZoneScopedN("Platform shutdown");
        context.Clear(); // L1: input, platform
        device.SetPlatform(nullptr);
        m_platform->Shutdown(); // SDL_Quit for SDL backends
        m_platform.reset();
    }

    xrDebug::Finalize();
    FrameMarkEnd(FRAME_MARK_APPLICATION_SHUTDOWN);
}

int CApplication::Run()
{
    HideSplash();
    // One device reference for the whole OS event loop.
    CRenderDevice& device = Device;
    device.Run();

    const bool hasEvents = m_platform->GetBackend() != xray::platform::Backend::Null;

    while (!m_platform->QuitRequested()) // pumps OS events
    {
        FrameMarkStart(FRAME_MARK_APPLICATION_RUN);
        bool canCallActivate = false;
        bool shouldActivate = false;

        SDL_Event events[MAX_WINDOW_EVENTS];
        int count = 0;
        if (hasEvents)
        {
            // SDL3: display and window sub-events are distinct event types in two ranges.
            count = SDL_PeepEvents(events, MAX_WINDOW_EVENTS, SDL_GETEVENT, SDL_EVENT_DISPLAY_FIRST,
                                   SDL_EVENT_DISPLAY_LAST);
            count = std::max(count, 0);
            const int windowCount = SDL_PeepEvents(events + count, static_cast<int>(MAX_WINDOW_EVENTS) - count,
                                                   SDL_GETEVENT, SDL_EVENT_WINDOW_FIRST, SDL_EVENT_WINDOW_LAST);
            count += std::max(windowCount, 0);
        }

        for (int i = 0; i < count; ++i)
        {
            const SDL_Event event = events[i];

            // Activation bookkeeping. Main-window events are matched by id (#220): an unknown or
            // destroyed window resolves to nullptr, which must not pass for the main window
            // (nor, before it exists, for its nullptr handle).
            switch (event.type)
            {
            case SDL_EVENT_WINDOW_SHOWN:
            case SDL_EVENT_WINDOW_FOCUS_GAINED:
            case SDL_EVENT_WINDOW_RESTORED:
            case SDL_EVENT_WINDOW_MAXIMIZED:
            case SDL_EVENT_WINDOW_HIDDEN:
            case SDL_EVENT_WINDOW_FOCUS_LOST:
            case SDL_EVENT_WINDOW_MINIMIZED:
            {
                const bool activated =
                    event.type == SDL_EVENT_WINDOW_SHOWN || event.type == SDL_EVENT_WINDOW_FOCUS_GAINED ||
                    event.type == SDL_EVENT_WINDOW_RESTORED || event.type == SDL_EVENT_WINDOW_MAXIMIZED;
                if (device.IsMainWindowEventId(event.window.windowID))
                {
                    canCallActivate = true;
                    shouldActivate = activated;
                }
                else if (SDL_Window* window = SDL_GetWindowFromID(event.window.windowID))
                    device.OnWindowActivate(window, activated);
                break;
            }
            } // switch (event.type)

            // RESTORED / MAXIMIZED also change the main window's size (title-bar zoom).
            device.ProcessEvent(event);
        } // for (int i = 0; i < count; ++i)

        // Workaround for screen blinking when there's too much timeouts
        if (canCallActivate)
        {
            device.OnWindowActivate(device.m_sdlWnd, shouldActivate);
        }

        device.ProcessFrame();

        FrameMarkEnd(FRAME_MARK_APPLICATION_RUN);
    } // while (!m_platform->QuitRequested())

    device.Shutdown();

    return 0;
}

void CApplication::ShowSplash(bool topmost)
{
    if (m_window)
        return;

    ZoneScoped;

    m_surface = std::move(ExtractSplashScreen());
    if (!m_surface)
    {
        Log("~ Couldn't create surface from image:", SDL_GetError());
        return;
    }

    SDL_WindowFlags flags = SDL_WINDOW_BORDERLESS | SDL_WINDOW_HIDDEN;

    if (topmost)
        flags |= SDL_WINDOW_ALWAYS_ON_TOP;

    // SDL3: SDL_CreateWindow has no position; centre afterwards.
    m_window = SDL_CreateWindow("OpenXRay", m_surface->w, m_surface->h, flags);
    if (!m_window)
    {
        Log("~ Couldn't create splash window:", SDL_GetError());
        SDL_DestroySurface(m_surface);
        m_surface = nullptr;
        return;
    }
    SDL_SetWindowPosition(m_window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
    SDL_ShowWindow(m_window);

    m_splash_thread = Threading::RunThread("Splash Thread", &CApplication::SplashProc, this);
    SDL_PumpEvents();
}

constexpr u32 SPLASH_FRAMERATE = 30;

void CApplication::SplashProc()
{
    {
        ZoneScopedN("Update splash image");
        const auto current = SDL_GetWindowSurface(m_window);
        SDL_BlitSurface(m_surface, nullptr, current, nullptr);
        SDL_UpdateWindowSurface(m_window);
    }
    while (!m_should_exit.load(std::memory_order_acquire))
    {
        Sleep(SPLASH_FRAMERATE);
    }
}

void CApplication::HideSplash()
{
    if (!m_window)
        return;

    ZoneScoped;

    m_should_exit.store(true, std::memory_order_release);
    m_splash_thread.join();

    SDL_DestroyWindow(m_window);
    m_window = nullptr;

    SDL_DestroySurface(m_surface);
    m_surface = nullptr;
}
