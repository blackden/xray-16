#ifndef __X_RAY_H__
#define __X_RAY_H__

#include <mutex>
#include <span>

#include "xrEngine/Engine.h"
#include "xrEngine/EngineContext.hpp"

#include "platform/IPlatform.hpp"

#include <memory>
#include <optional>

struct SDL_Window;
struct SDL_Surface;
class CRenderDevice;
class CConsole;
class CInput;

// definition
class CApplication final
{
    // Owns the engine (M3.7 #39): no L0–L3 globals. Members are created in this order and
    // destroyed explicitly in reverse by ~CApplication(); the context is declared first, so it
    // outlives every object that points into it, and is bound as the process-wide runtime
    // (xray::engine::Runtime()) for the whole lifetime.
    xray::engine::EngineContext m_context;

    // L1 `platform` (M2.4 #26): first thing created, last thing destroyed.
    std::unique_ptr<xray::platform::IPlatform> m_platform;
    xray::platform::Backend m_backend{};

    // L3 engine objects.
    std::unique_ptr<CRenderDevice> m_device;
    std::unique_ptr<CEngine> m_engine;
    std::unique_ptr<CConsole> m_console;
    std::unique_ptr<CInput> m_input;

    SDL_Window* m_window{};

    SDL_Surface* m_surface{};

    // `-max_frames <N>`: request a clean quit after N main-loop ticks (0 = run until quit).
    u32 m_max_frames{};

private:
    GameModule* m_game_module{};

private:
    void ShowSplash(bool topmost);
    void HideSplash();

    void InitConsole();
    void DestroyConsole();

public:
    // Platform backend for `commandLine` (`xray::platform::SelectBackend`), or nullopt when
    // the engine cannot start on it. `null` (`-platform null`, `-headless`, `-dedicated`) has
    // no display: it boots only with `-nogame`, `-qa_headless`, or `-qa <scenario>` (no splash,
    // no `shaders.xr`, renderer modules that need no window, see the entry point). Prints the
    // reason to stderr; the entry point exits with EXIT_FAILURE instead of aborting mid-startup.
    static std::optional<xray::platform::Backend> SelectPlatform(pcstr commandLine);

    // `backend` comes from SelectPlatform().
    CApplication(pcstr commandLine, xray::platform::Backend backend, GameModule* game,
                 std::span<RendererModule* const> modules);
    ~CApplication();

    CApplication(const CApplication&) = delete;
    CApplication& operator=(const CApplication&) = delete;

    int Run();
};

// Drains unhandled SDL3 events so the 65,535-entry queue cannot saturate; preserves
// QUIT, TERMINATING, DISPLAY_*, WINDOW_*, and GAMEPAD_ADDED..REMAPPED.
void DrainUnhandledSdlEvents(bool drain_input_ranges) noexcept;

#endif //__XR_BASE_H__
