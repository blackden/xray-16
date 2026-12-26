#pragma once

// L2 `render` (M3.3 #35, ADR-0003): the graphics API seam. One implementation per API:
// `xrRender_GL` (OpenGL 4.1 Core, `renderer_r3`), `xrRender_SDLGPU` (`renderer_sdl_gpu`), and `xrRenderNull`
// (`renderer_null`). No SDL / OpenGL / ImGui headers here: the window is an opaque native handle.

#include "render/ColorGrading.hpp" // ColorGrading (viewport post-process, #214)
#include "render/RenderDebug.hpp"
#include "render/RenderTypes.hpp"
#include "Include/xrRender/ImGuiRender.h"

#include <memory>
#include <vector>

namespace xray::render
{
enum class RenderBackendKind : uint8_t
{
    Null,
    OpenGL,
    SdlGpu,
};

struct RenderInitDesc
{
    void* native_window{}; // SDL_Window* for OpenGL / SDL_GPU (nullable for offscreen), ignored by null
    uint32_t width{1280};
    uint32_t height{720};
    bool fullscreen{};
    bool vsync{true};
};

struct RenderClearDesc
{
    Fcolor color{0.f, 0.f, 0.f, 1.f};
    float depth{1.f};
    uint8_t stencil{};
    bool clear_color{true};
    bool clear_depth{true};
    bool clear_stencil{true};
};

// Opaque handle of a backend resource; 0 is never a valid handle.
using RenderHandle = uint32_t;
inline constexpr RenderHandle INVALID_RENDER_HANDLE = 0;

enum class RenderBufferKind : uint8_t
{
    Vertex,
    Index,
    Constant,
};

enum class RenderFormat : uint8_t
{
    RGBA8,
    RGBA16F,
    R32F,
    Depth24Stencil8,
};

struct RenderTextureDesc
{
    uint32_t width{1};
    uint32_t height{1};
    RenderFormat format{RenderFormat::RGBA8};
    uint32_t mip_levels{1};
};

class XR_NOVTABLE IRenderBackend
{
public:
    virtual ~IRenderBackend() = default;

    [[nodiscard]] virtual RenderBackendKind GetKind() const noexcept = 0;
    [[nodiscard]] virtual const char* GetName() const noexcept = 0;

    // Device lifecycle
    virtual bool Create(const RenderInitDesc& desc) = 0;
    virtual void Destroy() = 0;
    virtual bool Reset(uint32_t width, uint32_t height) = 0;
    [[nodiscard]] virtual bool IsCreated() const noexcept = 0;
    [[nodiscard]] virtual DeviceState GetDeviceState() const = 0;
    // Re-check the context after sleep/wake (#168); false when the device must be reset.
    virtual bool ValidateContextAfterWake() = 0;
    // Main window focus changes, forwarded by L3 (window restore / minimize policy of the API).
    virtual void OnAppActivate() = 0;
    virtual void OnAppDeactivate() = 0;

    // Frame lifecycle
    virtual bool BeginFrame() = 0;
    virtual void EndFrame() = 0;
    virtual void Present(uint32_t src_width, uint32_t src_height) = 0;
    virtual void Clear(const RenderClearDesc& desc) = 0;
    // Per-frame CPU work (deferred deletes, MT dispatch). Called by RenderFrontend::TickFrame(),
    // which L3 (CEngine::OnFrame()) invokes once per frame; replaces the old `pureFrame`.
    virtual void OnFrame() = 0;

    // Post-process
    virtual void SetColorGrading(float gamma, float brightness, float contrast, const Fcolor& balance) = 0;
    [[nodiscard]] virtual ColorGrading GetColorGrading() const = 0;

    // Resources (stub-able: the null backend keeps them in memory)
    virtual RenderHandle CreateBuffer(RenderBufferKind kind, uint32_t size_bytes, const void* initial_data) = 0;
    virtual bool UpdateBuffer(RenderHandle buffer, uint32_t offset, uint32_t size_bytes, const void* data) = 0;
    virtual void DestroyBuffer(RenderHandle buffer) = 0;
    virtual RenderHandle CreateTexture(const RenderTextureDesc& desc) = 0;
    virtual void DestroyTexture(RenderHandle texture) = 0;
    virtual RenderHandle CreateRenderTarget(const RenderTextureDesc& desc) = 0;
    virtual void DestroyRenderTarget(RenderHandle target) = 0;

    // Dev UI renderer for this API (no-op object on the null backend).
    virtual std::unique_ptr<IImGuiRender> CreateImGuiRender() = 0;

    // Developer diagnostics (M3.6 #38), bridged to the dev tools by L3. Main thread, with the
    // backend's context current. The defaults expose nothing (null backend, tests).
    [[nodiscard]] virtual RenderDebugSnapshot GetDebugSnapshot() const { return {}; }
    // nullptr: the backend does not capture API errors.
    [[nodiscard]] virtual GLErrorRing* GetGLErrorRing() noexcept { return nullptr; }
    // nullptr: the backend has no pipeline toggles.
    [[nodiscard]] virtual RenderDebugToggles* GetDebugToggles() noexcept { return nullptr; }
    // Named render targets the backend can preview (2D textures only).
    virtual void EnumerateDebugRenderTargets(std::vector<RenderTargetDebugInfo>& out) const { out.clear(); }
    // Live shader reload; false: unsupported or refused.
    [[nodiscard]] virtual bool SupportsShaderHotReload() const noexcept { return false; }
    virtual bool RequestShaderReload() { return false; }
};
} // namespace xray::render
