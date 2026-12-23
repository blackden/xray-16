#pragma once

// L2 `devtools` (M3.6 #38): what `RendererPlayground` reads from the renderer. Implemented by L3
// over the render backend, so devtools never includes `render` (no L2->L2 edge). Plain data only.

#include <array>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace xray::devtools
{
struct RendererFrameStats
{
    float fps = 0.0f;
    float render_fps = 0.0f;
    float tps = 0.0f; // simulation ticks per second
    std::uint32_t draw_calls = 0;
    std::uint32_t vertices = 0;
    std::uint32_t polygons = 0;
};

// GL bindings sampled at panel-draw time (0 = none / unknown).
struct RendererGLState
{
    std::uint32_t vao = 0;
    std::uint32_t program = 0;
    std::uint32_t draw_fbo = 0;
    std::uint32_t read_fbo = 0;
};

struct RenderTargetInfo
{
    std::string name;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint64_t color_texture = 0; // ImTextureID for ImGui::Image (GL texture name)
    std::uint64_t depth_texture = 0;
    bool has_color = false;
    bool has_depth = false;
};

// Pipeline stages a developer can gate off to localise a visual bug; not persisted.
struct RendererDebugToggles
{
    bool shadows = true;   // sun shadow cascades + direct sun
    bool occlusion = true; // occlusion queries
    bool details = true;   // grass / detail objects
    bool wallmarks = true; // decals
    bool lights = true;    // point + spot lights
};

struct ShaderChangeEntry
{
    std::string path;
    std::uint64_t timestamp = 0; // seconds since epoch
};

struct GLErrorEntry
{
    std::uint32_t frame = 0;
    std::uint32_t error = 0;    // glGetError() value
    const char* expr = nullptr; // static storage (CHK_GL stringised expression)
    const char* file = nullptr; // static storage (__FILE__)
    int line = 0;
};

// Fixed ring of the last GL errors. Push may run on the render thread, Snapshot on the UI thread.
class GLErrorRing
{
public:
    static constexpr std::uint32_t capacity = 64;

    void Push(std::uint32_t error, const char* expr, const char* file, int line, std::uint32_t frame) noexcept;
    void Clear() noexcept;
    std::uint32_t Total() const noexcept; // pushes since the last Clear
    std::uint32_t Size() const noexcept;  // entries held, <= capacity
    // Oldest -> newest copy of the held entries; returns Total().
    std::uint32_t Snapshot(std::vector<GLErrorEntry>& out) const;

private:
    mutable std::mutex m_lock;
    std::array<GLErrorEntry, capacity> m_entries{};
    std::uint32_t m_head = 0; // next write slot
    std::uint32_t m_total = 0;
};

class IRendererDebugHost
{
public:
    virtual ~IRendererDebugHost() = default;

    virtual const char* GetRendererName() const = 0;
    virtual RendererFrameStats GetFrameStats() const = 0;
    virtual RendererGLState GetGLState() const = 0;
    virtual GLErrorRing* GetGLErrorRing() = 0; // nullptr: backend does not capture GL errors
    virtual void EnumerateRenderTargets(std::vector<RenderTargetInfo>& out) const = 0;
    virtual RendererDebugToggles* GetDebugToggles() = 0; // nullptr: backend exposes no toggles

    // Shader hot reload: change list from a file watcher + explicit reload trigger.
    virtual bool SupportsShaderHotReload() const = 0;
    virtual void GetShaderChanges(std::vector<ShaderChangeEntry>& out) const = 0;
    virtual void ClearShaderChanges() = 0;
    virtual bool RequestShaderReload() = 0; // false: reload refused / unsupported
    virtual std::string GetShaderCachePath() const = 0;
};
} // namespace xray::devtools
