#pragma once

// Shared SDL3 window used by the `macos` and `linux` backends.

#include "platform/IWindow.hpp"

#include <SDL3/SDL.h>

namespace xray::platform::sdl
{
class SdlWindow final : public IWindow
{
public:
    // Creates the window; IsValid() is false (SDL_GetError() set) on failure.
    explicit SdlWindow(const WindowDesc& desc);
    // Wraps a window created elsewhere; it is not destroyed by this object.
    explicit SdlWindow(SDL_Window* borrowed);
    ~SdlWindow() override;

    SdlWindow(const SdlWindow&) = delete;
    SdlWindow& operator=(const SdlWindow&) = delete;

    bool IsValid() const { return m_window != nullptr; }
    SDL_Window* Handle() const { return m_window; }

    void* GetNativeHandle() const override { return m_window; }
    std::uint32_t GetId() const override;

    void SetTitle(const char* title) override;
    void Show() override;
    void Hide() override;
    void Raise() override;

    void SetPosition(int x, int y) override;
    void GetPosition(int& x, int& y) const override;
    void SetSize(int width, int height) override;
    void GetSize(int& width, int& height) const override;
    void GetSizeInPixels(int& width, int& height) const override;
    float GetPixelDensity() const override;
    void SetMinimumSize(int width, int height) override;

    bool SetMode(WindowMode mode, const DisplayMode* fullscreen_mode = nullptr) override;
    WindowMode GetMode() const override;
    void SetBordered(bool bordered) override;
    void SetResizable(bool resizable) override;
    void SetAlwaysOnTop(bool on_top) override;
    int GetDisplayIndex() const override;

    bool HasInputFocus() const override;
    bool IsMinimized() const override;
    void SetMouseGrab(bool grab) override;
    void SetKeyboardGrab(bool grab) override;

    bool SetOpacity(float alpha) override;
    float GetOpacity() const override;
    bool SetParent(IWindow* parent) override;

    bool CreateGLContext(const GLContextDesc& desc) override;
    void DestroyGLContext() override;
    void* GetGLContext() const override { return m_gl_context; }
    bool MakeCurrent(bool current) override;
    bool SetSwapInterval(int interval) override;
    void SwapBuffers() override;

private:
    SDL_Window* m_window{};
    SDL_GLContext m_gl_context{};
    bool m_owned{};
};

// Index of `display` in SDL_GetDisplays(), or 0 when unknown.
int DisplayIndexOf(SDL_DisplayID display);
// SDL display id for an index into SDL_GetDisplays() (primary display when out of range).
SDL_DisplayID DisplayIdAt(int index);
// True when SDL video runs on `offscreen` or `dummy` (0 fullscreen modes in SDL 3.4.22).
bool IsHeadlessVideoDriver();
} // namespace xray::platform::sdl
