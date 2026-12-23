#pragma once

// Shared SDL3 IPlatform; `macos` and `linux` subclass it for OS specifics.

#include "platform/IPlatform.hpp"
#include "sdl/SdlInput.hpp"

namespace xray::platform::sdl
{
class SdlPlatform : public IPlatform
{
public:
    explicit SdlPlatform(Backend backend) : m_backend(backend) {}
    ~SdlPlatform() override;

    Backend GetBackend() const override { return m_backend; }

    bool Initialize(const PlatformDesc& desc) override;
    void Shutdown() override;
    void InstallCoreHooks() override;

    void PumpEvents() override;
    bool QuitRequested() override;
    void RequestQuit() override;

    std::string GetExecutableDir() const override;
    std::string GetUserPrefDir(const char* org, const char* app) const override;

    bool SetClipboardText(const char* utf8) override;
    bool GetClipboardText(std::string& out) const override;

    AssertionResult ShowMessage(const char* title, const char* message, bool simple, IWindow* parent) override;
    const char* GetLastError() const override;

    std::vector<DisplayInfo> GetDisplays() const override;
    std::unique_ptr<IWindow> CreateWindow(const WindowDesc& desc) override;
    std::unique_ptr<IWindow> WrapWindow(void* native_handle) override;

    IInput& GetInput() override { return m_input; }

    bool SetGammaRamp(IWindow& window, const std::uint16_t* red, const std::uint16_t* green, const std::uint16_t* blue,
                      int size) override;

protected:
    // OS-specific SDL hints, applied before SDL_Init.
    virtual void ApplyPlatformHints(const PlatformDesc& desc);

private:
    Backend m_backend;
    SdlInput m_input;
    bool m_initialized{};
    bool m_hooks_installed{};
};
} // namespace xray::platform::sdl
