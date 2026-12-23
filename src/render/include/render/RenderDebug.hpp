#pragma once

// L2 `render` (M3.6 #38): developer diagnostics of the render backend, backend-neutral and
// plain data. L3 (`xrEngine` DevToolsHost) bridges them to `devtools::IRendererDebugHost`:
// `render` never includes `devtools/` (no L2->L2 edge) and `devtools` never includes `render/`.
//
// The OpenGL backend captures GL errors into `GetGLErrorRing()` from its `CHK_GL` macro
// (`backend_opengl/stdafx.h`) and reads `GetRenderDebugToggles()` in its deferred path.

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace xray::render
{
inline constexpr std::uint32_t GL_ERROR_RING_CAPACITY = 64;

struct GLErrorRecord
{
    std::uint32_t frame = 0;    // backend frame (`GLErrorRing::AdvanceFrame`)
    std::uint32_t error = 0;    // glGetError() value
    const char* expr = nullptr; // static storage (CHK_GL stringised expression)
    const char* file = nullptr; // static storage (__FILE__)
    int line = 0;
};

// Fixed ring of the last GL errors. Push runs on the thread that issued the GL call,
// Snapshot on the UI thread; `Total` only grows (no Clear: readers track their own cursor).
class GLErrorRing
{
public:
    void Push(std::uint32_t error, const char* expr, const char* file, int line) noexcept;
    void AdvanceFrame() noexcept { m_frame.fetch_add(1, std::memory_order_relaxed); }
    [[nodiscard]] std::uint32_t Frame() const noexcept { return m_frame.load(std::memory_order_relaxed); }

    [[nodiscard]] std::uint64_t Total() const noexcept; // pushes since start
    // Records pushed after `since` (a previous Total()), oldest -> newest, at most the ring
    // capacity (older ones are lost). Returns the current Total().
    std::uint64_t CopySince(std::uint64_t since, std::vector<GLErrorRecord>& out) const;

    // Capture outside DEBUG builds (DEBUG always captures and still asserts). Off by default:
    // a glGetError per GL call is a pipeline sync on some drivers. L3 turns it on while the
    // dev tools are visible.
    void SetCaptureEnabled(bool enabled) noexcept { m_capture.store(enabled, std::memory_order_relaxed); }
    [[nodiscard]] bool IsCaptureEnabled() const noexcept { return m_capture.load(std::memory_order_relaxed); }

private:
    mutable std::mutex m_lock;
    std::array<GLErrorRecord, GL_ERROR_RING_CAPACITY> m_records{};
    std::uint64_t m_total = 0;
    std::atomic<std::uint32_t> m_frame{0};
    std::atomic<bool> m_capture{false};
};

// Process-wide ring of the GL backend (one GL renderer per process).
[[nodiscard]] GLErrorRing& GetGLErrorRing() noexcept;

// Pipeline stages a developer can gate off to localise a visual bug; not persisted.
struct RenderDebugToggles
{
    bool shadows = true;   // sun (shadow cascades + direct sun)
    bool occlusion = true; // light occlusion queries (off: every light is tested visible)
    bool details = true;   // grass / detail objects
    bool wallmarks = true; // decals
    bool lights = true;    // point + spot lights
};

// Process-wide toggles read by the backend render path.
[[nodiscard]] RenderDebugToggles& GetRenderDebugToggles() noexcept;

// Previous-frame counters and current GL bindings (0 = none / unknown).
struct RenderDebugSnapshot
{
    std::uint32_t draw_calls = 0;
    std::uint32_t vertices = 0;
    std::uint32_t polygons = 0;
    std::uint32_t vao = 0;
    std::uint32_t program = 0;
    std::uint32_t draw_fbo = 0;
    std::uint32_t read_fbo = 0;
};

struct RenderTargetDebugInfo
{
    std::string name;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint64_t color_texture = 0; // native texture name (GL), usable as an ImTextureID
    std::uint64_t depth_texture = 0;
    bool has_color = false;
    bool has_depth = false;
};
} // namespace xray::render
