#pragma once

// L1 `platform` (M2.4 #26): process-wide OS services behind one interface.
// Backends: `macos` / `linux` (SDL3) and `null` (headless: no display, no GL).
// Depends only on L0 `core` + SDL3; L2..L4 reach the OS through this.

#include "platform/IInput.hpp"
#include "platform/IWindow.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

enum class AssertionResult : int;

namespace xray::platform
{
enum class Backend : std::uint8_t
{
    MacOS,
    Linux,
    Null,
};

struct PlatformDesc
{
    std::string app_name = "OpenXRay";
    bool video = true;   // false = no window system (dedicated / tools)
    bool gamepad = true; // `-no_gamepad` turns it off
};

class IPlatform
{
public:
    virtual ~IPlatform() = default;

    virtual Backend GetBackend() const = 0;
    const char* GetBackendName() const;

    // Lifecycle. Initialize returns false with GetLastError() set on failure.
    virtual bool Initialize(const PlatformDesc& desc) = 0;
    virtual void Shutdown() = 0;

    // Fills `core::PlatformHooks` (clipboard, message box, last error, event
    // pump) so L0 can use them without knowing `platform`. Cleared by Shutdown.
    virtual void InstallCoreHooks() = 0;

    // Events. PumpEvents feeds the OS queue; QuitRequested pumps and peeks
    // for a quit request without removing it.
    virtual void PumpEvents() = 0;
    virtual bool QuitRequested() = 0;
    virtual void RequestQuit() = 0;

    // Paths, with a trailing '/'.
    virtual std::string GetExecutableDir() const = 0;
    virtual std::string GetUserPrefDir(const char* org, const char* app) const = 0;

    // Clipboard (UTF-8).
    virtual bool SetClipboardText(const char* utf8) = 0;
    virtual bool GetClipboardText(std::string& out) const = 0;

    // Modal error dialog; see `core::PlatformHooks::show_message`.
    virtual AssertionResult ShowMessage(const char* title, const char* message, bool simple, IWindow* parent) = 0;
    virtual const char* GetLastError() const = 0;

    // Displays and windows.
    virtual std::vector<DisplayInfo> GetDisplays() const = 0;
    virtual std::unique_ptr<IWindow> CreateWindow(const WindowDesc& desc) = 0;
    // Wrap a window created elsewhere (`SDL_Window*`); not owned.
    virtual std::unique_ptr<IWindow> WrapWindow(void* native_handle) = 0;

    virtual IInput& GetInput() = 0;

    // Hardware gamma ramp (`size` entries per channel, 0..65535) for the display
    // showing `window`. SDL3 dropped SDL_SetWindowGammaRamp: `macos` uses the
    // CoreGraphics transfer table, `linux` / `null` return false (GetLastError()).
    virtual bool SetGammaRamp(IWindow& window, const std::uint16_t* red, const std::uint16_t* green,
                              const std::uint16_t* blue, int size) = 0;
};
} // namespace xray::platform
