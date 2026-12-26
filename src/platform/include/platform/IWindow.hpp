#pragma once

// L1 `platform`: one OS window plus its optional OpenGL context (M2.4 #26).
// Sizes: "logical" = window points (what the OS and mouse report), "pixels" =
// drawable size (Retina: 2x logical). Render targets use pixels.

#include <cstdint>
#include <string>
#include <vector>

namespace xray::platform
{
enum class WindowMode : std::uint8_t
{
    Windowed,
    Borderless, // borderless window covering the desktop (fullscreen-desktop)
    Fullscreen, // exclusive mode, uses WindowDesc::refresh_rate when set
};

struct WindowDesc
{
    std::string title = "OpenXRay";
    int width = 640;  // logical size
    int height = 480; // logical size
    int display = 0;  // index into IPlatform::GetDisplays()
    WindowMode mode = WindowMode::Windowed;
    bool opengl = true;  // window will own a GL context
    bool vulkan = false; // window requires SDL_WINDOW_VULKAN (e.g. SDL_GPU on Linux)
    bool metal = false;  // window requires SDL_WINDOW_METAL (e.g. SDL_GPU on Apple)
    bool resizable = true;
    bool hidden = true; // created hidden; call Show() when ready
    bool borderless = false;
    bool high_dpi = true; // pixel size may differ from logical size
    bool always_on_top = false;
    bool centered = false;
    bool skip_taskbar = false; // utility window: no taskbar / window-list entry (ImGui viewports)
};

struct DisplayMode
{
    int width = 0;              // logical (SDL3 points); pixels = width * pixel_density
    int height = 0;             // logical
    float refresh_rate = 0.0f;  // Hz, 0 = unknown / desktop rate
    float pixel_density = 1.0f; // as a lookup target: <= 0 = native (highest density, Retina 2x)
};

// SDL3 `include_high_density_modes` for every closest-fullscreen-mode lookup
// (`IWindow::SetMode(Fullscreen)` and the engine's resolution check): HiDPI
// (Retina) modes count, matching the `w x h` tokens built from all display modes.
inline constexpr bool fullscreen_includes_high_density = true;

struct DisplayInfo
{
    std::uint32_t id = 0; // backend id, stable while connected
    std::string name;
    int x = 0, y = 0, width = 0, height = 0; // bounds in logical coordinates
    DisplayMode desktop;
    std::vector<DisplayMode> fullscreen_modes; // best first
};

struct GLContextDesc
{
    int major = 4;
    int minor = 1;
    bool core_profile = true;
    bool debug = false;
    int depth_bits = 0;
    int stencil_bits = 0;
    bool double_buffer = true;
};

class IWindow
{
public:
    virtual ~IWindow() = default;

    // Backend window handle (`SDL_Window*` for SDL backends, nullptr for `null`).
    // For legacy L2..L4 code that still calls SDL directly until M3.
    virtual void* GetNativeHandle() const = 0;
    virtual std::uint32_t GetId() const = 0;

    virtual void SetTitle(const char* title) = 0;
    virtual void Show() = 0;
    virtual void Hide() = 0;
    virtual void Raise() = 0;

    virtual void SetPosition(int x, int y) = 0;
    virtual void GetPosition(int& x, int& y) const = 0;
    virtual void SetSize(int width, int height) = 0;                 // logical
    virtual void GetSize(int& width, int& height) const = 0;         // logical
    virtual void GetSizeInPixels(int& width, int& height) const = 0; // drawable
    virtual float GetPixelDensity() const = 0;
    virtual void SetMinimumSize(int width, int height) = 0;

    virtual bool SetMode(WindowMode mode, const DisplayMode* fullscreen_mode = nullptr) = 0;
    virtual WindowMode GetMode() const = 0;
    virtual void SetBordered(bool bordered) = 0;
    virtual void SetResizable(bool resizable) = 0;
    virtual void SetAlwaysOnTop(bool on_top) = 0;
    virtual int GetDisplayIndex() const = 0;

    virtual bool HasInputFocus() const = 0;
    virtual bool IsMinimized() const = 0;
    virtual void SetMouseGrab(bool grab) = 0;
    virtual void SetKeyboardGrab(bool grab) = 0;

    // Whole-window opacity, clamped to 0..1 (ImGui viewport alpha). false when unsupported.
    virtual bool SetOpacity(float alpha) = 0;
    virtual float GetOpacity() const = 0;
    // Transient / child-of relation for secondary windows (ImGui child viewports); nullptr
    // detaches. The parent must outlive the relation.
    virtual bool SetParent(IWindow* parent) = 0;

    // OpenGL. CreateGLContext makes the context current on the calling thread.
    virtual bool CreateGLContext(const GLContextDesc& desc) = 0;
    virtual void DestroyGLContext() = 0;
    virtual void* GetGLContext() const = 0; // `SDL_GLContext`
    virtual bool MakeCurrent(bool current) = 0;
    virtual bool SetSwapInterval(int interval) = 0; // 0 off, 1 vsync, -1 adaptive
    virtual void SwapBuffers() = 0;
};
} // namespace xray::platform
