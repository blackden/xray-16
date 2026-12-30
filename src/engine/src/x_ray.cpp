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
#include "render/IRenderFrontend.hpp"
#include "xrEngine/SdlEventStorm.hpp"
#include "xr_input.h"

#include <cctype>

// global variables
constexpr size_t MAX_WINDOW_EVENTS = 32;
constexpr int MAX_WINDOW_EVENT_BATCHES = 64;

CInifile* pGameIni = nullptr;

string512 g_sLaunchOnExit_params{};
string512 g_sLaunchOnExit_app{};
string_path g_sLaunchWorkingFolder{};

// `dev_watchdog_seconds` (xr_ioc_cmd.cpp): main-thread hang watchdog, 0 = off.
extern int g_dev_watchdog_seconds;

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

void destroySettings()
{
    ZoneScoped;
    auto s = const_cast<CInifile**>(&pSettings);
    xr_delete(*s);

    auto so = const_cast<CInifile**>(&pSettingsOpenXRay);
    xr_delete(*so);

    xr_delete(pGameIni);
}

namespace
{
// `-<name> <u32>` from the command line, or `fallback`.
u32 ParseU32Arg(pcstr commandLine, pcstr name, u32 fallback)
{
    pcstr arg = commandLine ? strstr(commandLine, name) : nullptr;
    if (!arg)
        return fallback;
    unsigned value = 0;
    if (sscanf(arg + xr_strlen(name), " %u", &value) != 1)
        return fallback;
    return static_cast<u32>(value);
}
} // namespace

void CApplication::InitConsole()
{
    ZoneScoped;

    m_console = std::make_unique<CConsole>();
    m_context.console = m_console.get();

    m_console->Initialize();
    xr_strcpy(m_console->ConfigFile, "user.ltx");
    if (strstr(Core.Params, "-ltx "))
    {
        string64 c_name;
        sscanf(strstr(Core.Params, "-ltx ") + strlen("-ltx "), "%[^ ] ", c_name);
        xr_strcpy(m_console->ConfigFile, c_name);
    }
}

void CApplication::DestroyConsole()
{
    ZoneScoped;
    if (!m_console)
        return;
    m_console->Execute("cfg_save");
    m_console->Destroy();
    m_context.console = nullptr;
    m_console.reset();
}

// [[maybe_unused]]: FrameMarkStart/End expand to nothing without Tracy.
[[maybe_unused]] constexpr pcstr FRAME_MARK_APPLICATION_STARTUP = "Application startup";
[[maybe_unused]] constexpr pcstr FRAME_MARK_APPLICATION_SHUTDOWN = "Application shutdown";
[[maybe_unused]] constexpr pcstr FRAME_MARK_APPLICATION_RUN = "Application run";

namespace
{
bool HasWhitespaceDelimitedFlag(pcstr commandLine, pcstr flag, bool requireTrailingSpace = false)
{
    if (!commandLine || !flag)
        return false;
    const size_t flagLen = xr_strlen(flag);
    for (pcstr p = strstr(commandLine, flag); p; p = strstr(p + 1, flag))
    {
        const bool leftOk = (p == commandLine) || std::isspace(static_cast<unsigned char>(p[-1]));
        const char after = p[flagLen];
        const bool rightOk = requireTrailingSpace ? std::isspace(static_cast<unsigned char>(after))
                                                  : (after == '\0' || std::isspace(static_cast<unsigned char>(after)));
        if (leftOk && rightOk)
            return true;
    }
    return false;
}
} // namespace

std::optional<xray::platform::Backend> CApplication::SelectPlatform(pcstr commandLine)
{
    using namespace xray::platform;
    const Backend backend = SelectBackend(commandLine);
    if (backend != Backend::Null)
        return backend;

    // Headless boot (M3.7 #39, M5.0 #80): `null` has no display and no GL context, so it
    // requires `-nogame` (headless engine boot) or `-qa_headless` / `-qa <scenario>` (QA bot).
    if (commandLine && (strstr(commandLine, "-nogame") || HasWhitespaceDelimitedFlag(commandLine, "-qa_headless") ||
                        HasWhitespaceDelimitedFlag(commandLine, "-qa", true)))
    {
        return backend;
    }

    std::fprintf(stderr,
                 "OpenXRay: platform backend '%s' (-platform null, -headless, -dedicated) has no display;"
                 " the game needs a window. Use -platform %s, -nogame, or -qa_headless for a headless boot.\n",
                 BackendName(backend), BackendName(DefaultBackend()));
    std::fflush(stderr);
    return std::nullopt;
}

CApplication::CApplication(pcstr commandLine, xray::platform::Backend backend, GameModule* game,
                           std::span<RendererModule* const> modules)
    : m_backend(backend)
{
    TracySetProgramName("OpenXRay");
    Threading::SetCurrentThreadName("Primary thread");
    FrameMarkStart(FRAME_MARK_APPLICATION_STARTUP);

    xrDebug::Initialize(commandLine); // also records this thread for the hang watchdog

    using xray::platform::Backend;
    const bool headless = backend == Backend::Null;
    m_max_frames = ParseU32Arg(commandLine, "-max_frames", 0);

    // The engine objects exist from here to ~CApplication(); the runtime is bound first, so
    // their constructors (and the input task below) already reach each other through it.
    xray::engine::EngineContext& context = m_context;
    xray::engine::BindRuntime(&context);
    m_device = std::make_unique<CRenderDevice>();
    m_engine = std::make_unique<CEngine>(context);
    context.device = m_device.get();
    context.engine = m_engine.get();
    context.events = &m_engine->Event;

    CEngine& engine = *m_engine;
    CRenderDevice& device = *m_device;
    {
        ZoneScopedN("Platform init");
        using namespace xray::platform;
        m_platform = CreatePlatform(backend);
        R_ASSERT3(m_platform, "Platform backend is not available:", BackendName(backend));

        PlatformDesc desc;
        desc.video = !headless;
        desc.gamepad = desc.video && !strstr(commandLine, "-no_gamepad");
        R_ASSERT3(m_platform->Initialize(desc), "Unable to initialize platform", m_platform->GetLastError());
        m_platform->InstallCoreHooks();
        device.SetPlatform(m_platform.get());
        context.platform = m_platform.get();
        context.input = &m_platform->GetInput();
    }

    if (!headless && !strstr(commandLine, "-nosplash"))
    {
        const bool topmost = !strstr(commandLine, "-splashnotop");
        ShowSplash(topmost);
    }

    // SDL3: text input starts disabled (SDL2 needed SDL_StopTextInput here).
    // L2 audio: `null` for -nosound / -headless / -platform null (or a null platform), else OpenAL.
    {
        using xray::audio::AudioBackend;
        const AudioBackend audioBackend = headless ? AudioBackend::Null : xray::audio::SelectAudioBackend(commandLine);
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
    const bool captureInput = !strstr(Core.Params, "-i");
    m_input = std::make_unique<CInput>(captureInput);
    context.engine_input = m_input.get();
    InitConsole();

    // The game module reads EngineContext via EngineRuntime.hpp (M4.1 #50).
    engine.Initialize(game, modules); // syncs render services only (sound list task may still run)
    device.Initialize();
    context.main_window = device.GetWindow();
    // L2 dev tools (M3.6 #38): the ImGui platform layer needs the main window; the renderer's
    // ImGui backend is created later by device.Create().
    device.InitializeDevTools();
    context.devtools = &device.editor().Service();

    m_console->OnDeviceInitialize();

    m_console->Execute("default_controls");
    m_console->ExecuteScript(m_console->ConfigFile);

    TaskScheduler->Wait(createSoundDevicesList);
    // The sound manager is registered by the worker task; publish it from the main thread only now.
    context.sound = context.audio->GetSoundManager();
    engine.Sound.Create();

    // ...command line for auto start
    pcstr startArgs = strstr(Core.Params, "-start ");
    if (startArgs)
        m_console->Execute(startArgs + 1);
    pcstr loadArgs = strstr(Core.Params, "-load ");
    if (loadArgs)
        m_console->Execute(loadArgs + 1);

    // Initialize APP
    const auto& createLightAnim = TaskScheduler->AddTask([] { LALib.OnCreate(); });

    device.Create(); // headless: no render device, no `shaders.xr`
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
    // UI core and script engine are published into `context` by the game module itself.
    if (g_pGamePersistent)
        g_pGamePersistent->OnAppStart();
    else
        m_console->Show();

    FrameMarkEnd(FRAME_MARK_APPLICATION_STARTUP);
}

CApplication::~CApplication()
{
    FrameMarkStart(FRAME_MARK_APPLICATION_SHUTDOWN);

    // Deterministic reverse of startup, by layer (M3.7 #39): L4 game -> L3 engine / L2 services
    // -> L1 platform -> L0 core. Context pointers are dropped before their owners die. Each
    // phase beats the hang watchdog.
    xray::engine::EngineContext& context = m_context;
    CEngine& engine = *m_engine;
    CRenderDevice& device = *m_device;

    // Stop any synthetic event storm before tearing down L4/L3/L1 and SDL_Quit().
    xray::engine::SdlEventStorm::Shared().Stop();

    // L4: game. UI core and script engine die in OnAppEnd / destroy_persistent.
    xrDebug::Heartbeat();
    if (TaskScheduler)
    {
        TaskScheduler->Pause(false);
        TaskScheduler->Drain();
    }
    if (xray::engine::GetGameLevel())
    {
        if (!engine.Event.Peek("KERNEL:disconnect"))
            engine.Event.Defer("KERNEL:disconnect");
        if (!engine.Event.Peek("KERNEL:quit"))
            engine.Event.Defer("KERNEL:quit");
        engine.Event.OnFrame();
    }
    if (g_pGamePersistent)
        g_pGamePersistent->OnAppEnd();
    if (m_game_module)
        m_game_module->destroy_persistent(g_pGamePersistent);
    context.ClearGame();

    engine.Event.Dump();

    // L3: engine objects that only the game and the console use.
    xrDebug::Heartbeat();
    context.engine_input = nullptr;
    m_input.reset();
    destroySettings();

    LALib.OnDestroy();

    DestroyConsole();

    // L2 services, then the device and the engine (which finalizes the game module).
    xrDebug::Heartbeat();
    device.CleanupVideoModes();
    context.devtools = nullptr;
    device.DestroyDevTools(); // before device.Destroy(): viewport windows and the main window die there
    context.ClearSound();     // IAudio::Shutdown() then closes the device
    engine.Sound.Destroy();

    context.main_window = nullptr;
    device.Destroy();
    engine.Destroy(); // finalizes the game module, drops render, L2 and L3 pointers
    if (TaskScheduler)
        TaskScheduler->Shutdown();
    context.engine = nullptr;
    context.device = nullptr;
    m_engine.reset();
    device.SetPlatform(nullptr);
    m_device.reset();

    // L1: platform.
    xrDebug::Heartbeat();
    {
        ZoneScopedN("Platform shutdown");
        context.Clear();        // L1: input, platform
        m_platform->Shutdown(); // SDL_Quit for SDL backends
        m_platform.reset();
    }

    // L0: core.
    xrDebug::Heartbeat();
    Core._destroy();

    xray::engine::BindRuntime(nullptr);
    xrDebug::Finalize(); // stops the watchdog
    FrameMarkEnd(FRAME_MARK_APPLICATION_SHUTDOWN);
}

void DrainUnhandledSdlEvents(bool drain_input_ranges) noexcept
{
    if (!SDL_WasInit(SDL_INIT_EVENTS))
        return;

    // Never flush SDL_EVENT_QUIT, SDL_EVENT_TERMINATING, SDL_EVENT_DISPLAY_*,
    // SDL_EVENT_WINDOW_*, or SDL_EVENT_GAMEPAD_ADDED..SDL_EVENT_GAMEPAD_REMAPPED.
    SDL_FlushEvents(SDL_EVENT_LOW_MEMORY, SDL_EVENT_SYSTEM_THEME_CHANGED);
    SDL_FlushEvents(SDL_EVENT_KEYBOARD_ADDED, SDL_EVENT_SCREEN_KEYBOARD_HIDDEN);
    SDL_FlushEvents(SDL_EVENT_MOUSE_ADDED, SDL_EVENT_MOUSE_REMOVED);
    SDL_FlushEvents(SDL_EVENT_JOYSTICK_AXIS_MOTION, SDL_EVENT_JOYSTICK_UPDATE_COMPLETE);
    SDL_FlushEvents(SDL_EVENT_GAMEPAD_UPDATE_COMPLETE, SDL_EVENT_GAMEPAD_STEAM_HANDLE_UPDATED);
    SDL_FlushEvents(SDL_EVENT_FINGER_DOWN, SDL_EVENT_LAST);

    if (drain_input_ranges)
    {
        SDL_FlushEvents(SDL_EVENT_KEY_DOWN, SDL_EVENT_KEYMAP_CHANGED);
        SDL_FlushEvents(SDL_EVENT_MOUSE_MOTION, SDL_EVENT_MOUSE_WHEEL);
        SDL_FlushEvents(SDL_EVENT_GAMEPAD_AXIS_MOTION, SDL_EVENT_GAMEPAD_BUTTON_UP);
        SDL_FlushEvents(SDL_EVENT_GAMEPAD_TOUCHPAD_DOWN, SDL_EVENT_GAMEPAD_SENSOR_UPDATE);
    }
}

void DrainWindowAndDisplayEvents(CRenderDevice& device) noexcept
{
    if (!SDL_WasInit(SDL_INIT_EVENTS))
        return;

    bool canCallActivate = false;
    bool shouldActivate = false;
    SDL_Event events[MAX_WINDOW_EVENTS];

    for (int batch = 0; batch < MAX_WINDOW_EVENT_BATCHES; ++batch)
    {
        // SDL3: display and window sub-events are distinct event types in two ranges.
        int count =
            SDL_PeepEvents(events, MAX_WINDOW_EVENTS, SDL_GETEVENT, SDL_EVENT_DISPLAY_FIRST, SDL_EVENT_DISPLAY_LAST);
        count = std::max(count, 0);
        if (count < static_cast<int>(MAX_WINDOW_EVENTS))
        {
            const int windowCount = SDL_PeepEvents(events + count, static_cast<int>(MAX_WINDOW_EVENTS) - count,
                                                   SDL_GETEVENT, SDL_EVENT_WINDOW_FIRST, SDL_EVENT_WINDOW_LAST);
            count += std::max(windowCount, 0);
        }
        if (count <= 0)
            break;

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
                {
                    device.OnWindowActivate(window, activated);
                }
                break;
            }
            } // switch (event.type)

            // RESTORED / MAXIMIZED also change the main window's size (title-bar zoom).
            device.ProcessEvent(event);
        } // for (int i = 0; i < count; ++i)

        if (count < static_cast<int>(MAX_WINDOW_EVENTS))
            break;
    }

    // Workaround for screen blinking when there's too much timeouts: apply final activation state.
    if (canCallActivate)
        device.OnWindowActivate(device.m_sdlWnd, shouldActivate);
}

int CApplication::Run()
{
    HideSplash();
    // One device reference for the whole OS event loop.
    CRenderDevice& device = *m_device;
    device.Run();

    // Main-thread hang watchdog (#63, #75): `dev_watchdog_seconds` from user.ltx (read by now),
    // or `-watchdog <sec>`. Runtime changes of the cvar do not reconfigure it.
    const u32 watchdogSeconds =
        ParseU32Arg(Core.Params, "-watchdog", static_cast<u32>(std::max(g_dev_watchdog_seconds, 0)));
    xrDebug::StartWatchdog(watchdogSeconds);

    xray::engine::ResetInputProcessStats();
    const bool cliEventStorm = HasWhitespaceDelimitedFlag(Core.Params, "-qa_event_storm");
    if (cliEventStorm)
    {
        xray::engine::SdlEventStormConfig stormCfg{};
        stormCfg.rate_hz = 500;
        stormCfg.window_id = device.m_sdlWnd ? static_cast<u32>(SDL_GetWindowID(device.m_sdlWnd)) : 0u;
        xray::engine::SdlEventStorm::Shared().Start(stormCfg);
    }

    const bool hasEvents = m_backend != xray::platform::Backend::Null;
    u32 frames = 0;
    bool frameLimitReached = false;
    bool sawStormActive = cliEventStorm;
    bool quitQueuedAtFrameEnd = false;
    u32 framesAfterQuitQueued = 0;

    while (!m_platform->QuitRequested()) // pumps OS events
    {
        FrameMarkStart(FRAME_MARK_APPLICATION_RUN);
        xrDebug::Heartbeat();
        if (quitQueuedAtFrameEnd)
            ++framesAfterQuitQueued;

        if (hasEvents)
            DrainWindowAndDisplayEvents(device);

        const bool inputSkippedBeforeFrame = !device.b_is_Ready || !g_loading_events.empty();
        device.ProcessFrame();

        // `-max_frames <N>`: the same clean quit as the `quit` console command; the engine
        // handles both events on the next frames and requests the platform quit.
        if (m_max_frames && !frameLimitReached && ++frames >= m_max_frames)
        {
            frameLimitReached = true;
            Msg("* -max_frames %u reached: quitting", m_max_frames);
            m_engine->Event.Defer("KERNEL:disconnect");
            m_engine->Event.Defer("KERNEL:quit");
        }

        if (hasEvents)
        {
            const bool drainInputRanges = !m_input || !SDL_WasInit(SDL_INIT_VIDEO) || inputSkippedBeforeFrame ||
                                          device.dwPrecacheFrame != 0 || device.IsAnselActive;
            DrainUnhandledSdlEvents(drainInputRanges);
            if (SDL_WasInit(SDL_INIT_EVENTS) && (SDL_HasEvent(SDL_EVENT_QUIT) || SDL_HasEvent(SDL_EVENT_TERMINATING)))
            {
                quitQueuedAtFrameEnd = true;
            }
        }

        if (xray::engine::SdlEventStorm::Shared().IsRunning())
            sawStormActive = true;

        FrameMarkEnd(FRAME_MARK_APPLICATION_RUN);
    } // while (!m_platform->QuitRequested())

    if (sawStormActive || xray::engine::SdlEventStorm::Shared().IsRunning())
    {
        Msg("* [QA] STORM_QUIT quit_frames=%u", framesAfterQuitQueued);
        xray::engine::SdlEventStorm::Shared().Stop();
    }

    // OS-initiated quit (`Cmd+Q` / `SDL_EVENT_QUIT`) bypasses `KERNEL:disconnect` + `KERNEL:quit`.
    // Tear down any active level via the normal event path before `device.Shutdown()` and `~CApplication()`.
    if (xray::engine::GetGameLevel() || m_engine->Event.Peek("KERNEL:disconnect"))
    {
        xrDebug::Heartbeat();
        if (m_input)
            m_input->GrabInput(false);
        if (!m_engine->Event.Peek("KERNEL:disconnect"))
            m_engine->Event.Defer("KERNEL:disconnect");
        if (!m_engine->Event.Peek("KERNEL:quit"))
            m_engine->Event.Defer("KERNEL:quit");
        m_engine->Event.OnFrame();
        if (m_engine->GetContext().render_frontend)
            m_engine->GetContext().render_frontend->TickFrame();
    }

    xrDebug::Heartbeat();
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

    {
        ZoneScopedN("Update splash image");
        if (SDL_Surface* const current = SDL_GetWindowSurface(m_window))
        {
            SDL_BlitSurface(m_surface, nullptr, current, nullptr);
            SDL_UpdateWindowSurface(m_window);
        }
    }
    SDL_PumpEvents();
}

void CApplication::HideSplash()
{
    if (!m_window)
        return;

    ZoneScoped;

    SDL_DestroyWindow(m_window);
    m_window = nullptr;

    SDL_DestroySurface(m_surface);
    m_surface = nullptr;
}
