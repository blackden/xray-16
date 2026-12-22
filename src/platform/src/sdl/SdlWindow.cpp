#include "sdl/SdlWindow.hpp"

namespace xray::platform::sdl
{
int DisplayIndexOf(SDL_DisplayID display)
{
    int count = 0;
    SDL_DisplayID* displays = SDL_GetDisplays(&count);
    int result = 0;
    for (int i = 0; displays && i < count; ++i)
    {
        if (displays[i] == display)
        {
            result = i;
            break;
        }
    }
    SDL_free(displays);
    return result;
}

SDL_DisplayID DisplayIdAt(int index)
{
    int count = 0;
    SDL_DisplayID* displays = SDL_GetDisplays(&count);
    SDL_DisplayID result = SDL_GetPrimaryDisplay();
    if (displays && index >= 0 && index < count)
        result = displays[index];
    SDL_free(displays);
    return result;
}

SdlWindow::SdlWindow(const WindowDesc& desc) : m_owned(true)
{
    SDL_WindowFlags flags = 0;
    if (desc.opengl)
        flags |= SDL_WINDOW_OPENGL;
    if (desc.resizable)
        flags |= SDL_WINDOW_RESIZABLE;
    if (desc.hidden)
        flags |= SDL_WINDOW_HIDDEN;
    if (desc.borderless)
        flags |= SDL_WINDOW_BORDERLESS;
    if (desc.high_dpi)
        flags |= SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (desc.always_on_top)
        flags |= SDL_WINDOW_ALWAYS_ON_TOP;

    m_window = SDL_CreateWindow(desc.title.c_str(), desc.width, desc.height, flags);
    if (!m_window)
        return;

    if (desc.centered)
    {
        const SDL_DisplayID display = DisplayIdAt(desc.display);
        SDL_SetWindowPosition(m_window, SDL_WINDOWPOS_CENTERED_DISPLAY(display),
                              SDL_WINDOWPOS_CENTERED_DISPLAY(display));
    }
    if (desc.mode != WindowMode::Windowed)
        SetMode(desc.mode);
}

SdlWindow::SdlWindow(SDL_Window* borrowed) : m_window(borrowed), m_owned(false) {}

SdlWindow::~SdlWindow()
{
    if (m_owned)
    {
        DestroyGLContext();
        if (m_window)
            SDL_DestroyWindow(m_window);
    }
}

std::uint32_t SdlWindow::GetId() const
{
    return SDL_GetWindowID(m_window);
}

void SdlWindow::SetTitle(const char* title)
{
    SDL_SetWindowTitle(m_window, title);
}

void SdlWindow::Show()
{
    SDL_ShowWindow(m_window);
}

void SdlWindow::Hide()
{
    SDL_HideWindow(m_window);
}

void SdlWindow::Raise()
{
    SDL_RaiseWindow(m_window);
}

void SdlWindow::SetPosition(int x, int y)
{
    SDL_SetWindowPosition(m_window, x, y);
}

void SdlWindow::GetPosition(int& x, int& y) const
{
    x = y = 0;
    SDL_GetWindowPosition(m_window, &x, &y);
}

void SdlWindow::SetSize(int width, int height)
{
    SDL_SetWindowSize(m_window, width, height);
}

void SdlWindow::GetSize(int& width, int& height) const
{
    width = height = 0;
    SDL_GetWindowSize(m_window, &width, &height);
}

void SdlWindow::GetSizeInPixels(int& width, int& height) const
{
    width = height = 0;
    SDL_GetWindowSizeInPixels(m_window, &width, &height);
}

float SdlWindow::GetPixelDensity() const
{
    const float density = SDL_GetWindowPixelDensity(m_window);
    return density > 0.0f ? density : 1.0f;
}

void SdlWindow::SetMinimumSize(int width, int height)
{
    SDL_SetWindowMinimumSize(m_window, width, height);
}

bool SdlWindow::SetMode(WindowMode mode, const DisplayMode* fullscreen_mode)
{
    switch (mode)
    {
    case WindowMode::Windowed:
        return SDL_SetWindowFullscreen(m_window, false);

    case WindowMode::Borderless:
        // nullptr mode = fullscreen desktop (borderless, desktop resolution)
        return SDL_SetWindowFullscreenMode(m_window, nullptr) && SDL_SetWindowFullscreen(m_window, true);

    case WindowMode::Fullscreen:
    {
        const SDL_DisplayID display = SDL_GetDisplayForWindow(m_window);
        SDL_DisplayMode closest{};
        int width = 0, height = 0;
        float refresh = 0.0f;
        if (fullscreen_mode)
        {
            width = fullscreen_mode->width;
            height = fullscreen_mode->height;
            refresh = fullscreen_mode->refresh_rate;
        }
        else
            GetSizeInPixels(width, height);

        if (!SDL_GetClosestFullscreenDisplayMode(display, width, height, refresh, fullscreen_includes_high_density,
                                                 &closest))
            return false;
        return SDL_SetWindowFullscreenMode(m_window, &closest) && SDL_SetWindowFullscreen(m_window, true);
    }
    }
    return false;
}

WindowMode SdlWindow::GetMode() const
{
    if (!(SDL_GetWindowFlags(m_window) & SDL_WINDOW_FULLSCREEN))
        return WindowMode::Windowed;
    return SDL_GetWindowFullscreenMode(m_window) ? WindowMode::Fullscreen : WindowMode::Borderless;
}

void SdlWindow::SetBordered(bool bordered)
{
    SDL_SetWindowBordered(m_window, bordered);
}

void SdlWindow::SetResizable(bool resizable)
{
    SDL_SetWindowResizable(m_window, resizable);
}

void SdlWindow::SetAlwaysOnTop(bool on_top)
{
    SDL_SetWindowAlwaysOnTop(m_window, on_top);
}

int SdlWindow::GetDisplayIndex() const
{
    return DisplayIndexOf(SDL_GetDisplayForWindow(m_window));
}

bool SdlWindow::HasInputFocus() const
{
    return (SDL_GetWindowFlags(m_window) & SDL_WINDOW_INPUT_FOCUS) != 0;
}

bool SdlWindow::IsMinimized() const
{
    return (SDL_GetWindowFlags(m_window) & SDL_WINDOW_MINIMIZED) != 0;
}

void SdlWindow::SetMouseGrab(bool grab)
{
    SDL_SetWindowMouseGrab(m_window, grab);
}

void SdlWindow::SetKeyboardGrab(bool grab)
{
    SDL_SetWindowKeyboardGrab(m_window, grab);
}

bool SdlWindow::CreateGLContext(const GLContextDesc& desc)
{
    if (m_gl_context)
        return true;

    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, desc.major);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, desc.minor);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK,
                        desc.core_profile ? SDL_GL_CONTEXT_PROFILE_CORE : SDL_GL_CONTEXT_PROFILE_COMPATIBILITY);
    if (desc.debug)
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_DEBUG_FLAG);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, desc.double_buffer ? 1 : 0);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, desc.depth_bits);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, desc.stencil_bits);

    m_gl_context = SDL_GL_CreateContext(m_window); // also makes it current
    return m_gl_context != nullptr;
}

void SdlWindow::DestroyGLContext()
{
    if (!m_gl_context)
        return;
    if (SDL_GL_GetCurrentContext() == m_gl_context)
        SDL_GL_MakeCurrent(nullptr, nullptr);
    SDL_GL_DestroyContext(m_gl_context);
    m_gl_context = nullptr;
}

bool SdlWindow::MakeCurrent(bool current)
{
    if (!current)
        return SDL_GL_MakeCurrent(nullptr, nullptr);
    return m_gl_context && SDL_GL_MakeCurrent(m_window, m_gl_context);
}

bool SdlWindow::SetSwapInterval(int interval)
{
    return SDL_GL_SetSwapInterval(interval);
}

void SdlWindow::SwapBuffers()
{
    SDL_GL_SwapWindow(m_window);
}
} // namespace xray::platform::sdl
