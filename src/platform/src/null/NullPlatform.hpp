#pragma once

// `null` backend: headless, zero displays, no GL (tests, CI, dedicated).
// Windows are plain state holders; GL context creation fails cleanly.

#include "platform/IPlatform.hpp"

#include <atomic>
#include <mutex>
#include <string>

namespace xray::platform::null
{
class NullWindow final : public IWindow
{
public:
    explicit NullWindow(const WindowDesc& desc);

    void* GetNativeHandle() const override { return nullptr; }
    std::uint32_t GetId() const override { return m_id; }

    void SetTitle(const char* title) override { m_title = title ? title : ""; }
    void Show() override { m_visible = true; }
    void Hide() override { m_visible = false; }
    void Raise() override {}

    void SetPosition(int x, int y) override { m_x = x, m_y = y; }
    void GetPosition(int& x, int& y) const override { x = m_x, y = m_y; }
    void SetSize(int width, int height) override { m_width = width, m_height = height; }
    void GetSize(int& width, int& height) const override { width = m_width, height = m_height; }
    void GetSizeInPixels(int& width, int& height) const override { GetSize(width, height); }
    float GetPixelDensity() const override { return 1.0f; }
    void SetMinimumSize(int, int) override {}

    bool SetMode(WindowMode mode, const DisplayMode* = nullptr) override;
    WindowMode GetMode() const override { return m_mode; }
    void SetBordered(bool) override {}
    void SetResizable(bool) override {}
    void SetAlwaysOnTop(bool) override {}
    int GetDisplayIndex() const override { return 0; }

    bool HasInputFocus() const override { return false; }
    bool IsMinimized() const override { return false; }
    void SetMouseGrab(bool) override {}
    void SetKeyboardGrab(bool) override {}

    // Bookkeeping only: lets headless tests observe what a caller asked for.
    bool SetOpacity(float alpha) override;
    float GetOpacity() const override { return m_opacity; }
    bool SetParent(IWindow* parent) override;
    IWindow* GetParent() const { return m_parent; }
    bool IsVisible() const { return m_visible; }
    bool SkipsTaskbar() const { return m_skip_taskbar; }

    bool CreateGLContext(const GLContextDesc&) override { return false; }
    void DestroyGLContext() override {}
    void* GetGLContext() const override { return nullptr; }
    bool MakeCurrent(bool current) override { return !current; }
    bool SetSwapInterval(int) override { return false; }
    void SwapBuffers() override {}

private:
    std::string m_title;
    std::uint32_t m_id;
    int m_x{}, m_y{}, m_width{}, m_height{};
    WindowMode m_mode{WindowMode::Windowed};
    IWindow* m_parent{};
    float m_opacity{1.0f};
    bool m_visible{};
    bool m_skip_taskbar{};
};

class NullInput final : public IInput
{
public:
    const bool* GetKeyboardState(int* numkeys) const override;
    std::uint16_t GetModState() const override { return 0; }
    std::uint32_t GetKeyFromScancode(int) const override { return 0; }
    int GetScancodeFromKey(std::uint32_t) const override { return 0; }
    const char* GetScancodeName(int) const override { return ""; }
    const char* GetKeyName(std::uint32_t) const override { return ""; }

    std::uint32_t GetMouseState(float* x, float* y) const override;
    bool SetRelativeMouseMode(IWindow&, bool enabled) override { return m_relative = enabled, true; }
    bool GetRelativeMouseMode(const IWindow&) const override { return m_relative; }
    void WarpMouse(IWindow&, float, float) override {}
    void ShowCursor(bool show) override { m_cursor_visible = show; }
    bool IsCursorVisible() const override { return m_cursor_visible; }
    bool SetSystemCursor(SystemCursor cursor) override { return m_cursor = cursor, true; }
    SystemCursor GetSystemCursor() const override { return m_cursor; }
    bool CaptureMouse(bool enabled) override { return m_captured = enabled, true; }
    void SetMouseFocusClickthrough(bool enabled) override { m_clickthrough = enabled; }

    void StartTextInput(IWindow&) override { m_text_input = true; }
    void StopTextInput(IWindow&) override { m_text_input = false; }
    bool IsTextInputActive(const IWindow&) const override { return m_text_input; }
    bool SetTextInputArea(IWindow&, int x, int y, int w, int h, int cursor) override;

    struct TextInputArea
    {
        int x, y, w, h, cursor;
    };
    TextInputArea GetTextInputArea() const { return m_text_area; }
    bool IsMouseCaptured() const { return m_captured; }
    bool IsMouseFocusClickthrough() const { return m_clickthrough; }

private:
    TextInputArea m_text_area{};
    SystemCursor m_cursor{SystemCursor::Arrow};
    bool m_relative{};
    bool m_cursor_visible{true};
    bool m_text_input{};
    bool m_captured{};
    bool m_clickthrough{};
};

class NullPlatform final : public IPlatform
{
public:
    ~NullPlatform() override;

    Backend GetBackend() const override { return Backend::Null; }

    bool Initialize(const PlatformDesc&) override { return true; }
    void Shutdown() override;
    void InstallCoreHooks() override;

    void PumpEvents() override {}
    bool QuitRequested() override { return m_quit.load(std::memory_order_acquire); }
    void RequestQuit() override { m_quit.store(true, std::memory_order_release); }

    std::string GetExecutableDir() const override;
    std::string GetUserPrefDir(const char* org, const char* app) const override;

    // In-process clipboard: copy/paste round-trips inside one run.
    bool SetClipboardText(const char* utf8) override;
    bool GetClipboardText(std::string& out) const override;

    // stderr; `simple` → ok, otherwise `undefined` (no dialog could be shown).
    AssertionResult ShowMessage(const char* title, const char* message, bool simple, IWindow* parent) override;
    const char* GetLastError() const override { return "null platform: no display"; }

    std::vector<DisplayInfo> GetDisplays() const override { return {}; }
    std::unique_ptr<IWindow> CreateWindow(const WindowDesc& desc) override;
    std::unique_ptr<IWindow> WrapWindow(void*) override { return nullptr; }

    IInput& GetInput() override { return m_input; }

    bool SetGammaRamp(IWindow&, const std::uint16_t*, const std::uint16_t*, const std::uint16_t*, int) override
    {
        return false;
    }

private:
    NullInput m_input;
    mutable std::mutex m_clipboard_mutex;
    std::string m_clipboard;
    std::atomic<bool> m_quit{false};
    bool m_hooks_installed{};
};
} // namespace xray::platform::null
