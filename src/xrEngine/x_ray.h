#ifndef __X_RAY_H__
#define __X_RAY_H__

#include <mutex>
#include <array>

#include "xrEngine/Engine.h"

#include "platform/IPlatform.hpp"

#include <memory>
#include <optional>

struct SDL_Window;
struct SDL_Surface;

// definition
class CApplication final
{
    // L1 `platform` (M2.4 #26): first thing created, last thing destroyed.
    std::unique_ptr<xray::platform::IPlatform> m_platform;

    SDL_Window* m_window{};
    std::thread m_splash_thread;
    std::atomic_bool m_should_exit;

    SDL_Surface* m_surface{};

private:
    GameModule* m_game_module{};

private:
    void SplashProc();

    void ShowSplash(bool topmost);
    void HideSplash();

public:
    // Platform backend for `commandLine` (`xray::platform::SelectBackend`), or nullopt when
    // the engine cannot start on it: `null` (`-platform null`, `-headless`, `-dedicated`)
    // has no display and no GL context for the renderer. Prints the reason to stderr;
    // the entry point exits with EXIT_FAILURE instead of aborting mid-startup.
    static std::optional<xray::platform::Backend> SelectPlatform(pcstr commandLine);

    // `backend` comes from SelectPlatform().
    CApplication(pcstr commandLine, xray::platform::Backend backend, GameModule* game,
                 const std::array<RendererModule*, 1>& modules);
    ~CApplication();

    int Run();
};

#endif //__XR_BASE_H__
