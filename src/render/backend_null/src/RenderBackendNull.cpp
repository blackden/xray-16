#include "render/RenderBackendNull.hpp"

#include "NullServices.hpp"

#include <cstring>
#include <unordered_map>
#include <vector>

namespace xray::render
{
namespace
{
class NullImGuiRender final : public IImGuiRender
{
public:
    void Copy(IImGuiRender&) override {}
    void Frame() override {}
    void Render(ImDrawData*) override {}
    void OnDeviceCreate(ImGuiContext*) override {}
    void OnDeviceDestroy() override {}
    void OnDeviceResetBegin() override {}
    void OnDeviceResetEnd() override {}
};

class RenderBackendNull final : public IRenderBackend
{
public:
    ~RenderBackendNull() override { Destroy(); }

    RenderBackendKind GetKind() const noexcept override { return RenderBackendKind::Null; }
    const char* GetName() const noexcept override { return RENDERER_NULL_MODE; }

    bool Create(const RenderInitDesc& desc) override
    {
        if (m_created || desc.width == 0 || desc.height == 0)
            return false;
        m_width = desc.width;
        m_height = desc.height;
        m_created = true;
        m_in_frame = false;
        return true;
    }

    void Destroy() override
    {
        m_created = false;
        m_in_frame = false;
        m_buffers.clear();
        m_textures.clear();
        m_targets.clear();
    }

    bool Reset(uint32_t width, uint32_t height) override
    {
        if (!m_created || width == 0 || height == 0)
            return false;
        m_width = width;
        m_height = height;
        return true;
    }

    bool IsCreated() const noexcept override { return m_created; }
    DeviceState GetDeviceState() const override { return m_created ? DeviceState::Normal : DeviceState::Lost; }
    bool ValidateContextAfterWake() override { return m_created; }
    void OnAppActivate() override {}
    void OnAppDeactivate() override {}

    bool BeginFrame() override
    {
        if (!m_created || m_in_frame)
            return false;
        m_in_frame = true;
        ++m_stats.frames_begun;
        return true;
    }

    void EndFrame() override
    {
        if (!m_in_frame)
            return;
        m_in_frame = false;
        ++m_stats.frames_ended;
    }

    void Present(uint32_t, uint32_t) override
    {
        if (m_created && !m_in_frame)
            ++m_stats.frames_presented;
    }

    void Clear(const RenderClearDesc&) override
    {
        if (m_created)
            ++m_stats.clears;
    }

    void OnFrame() override { ++m_stats.ticks; }

    void SetColorGrading(float gamma, float brightness, float contrast, const Fcolor& balance) override
    {
        m_grading = ColorGrading{gamma, brightness, contrast, balance};
    }
    ColorGrading GetColorGrading() const override { return m_grading; }

    RenderHandle CreateBuffer(RenderBufferKind, uint32_t size_bytes, const void* initial_data) override
    {
        if (!m_created || size_bytes == 0)
            return INVALID_RENDER_HANDLE;
        std::vector<uint8_t> bytes(size_bytes, uint8_t{0});
        if (initial_data)
            std::memcpy(bytes.data(), initial_data, size_bytes);
        const RenderHandle h = NextHandle();
        m_buffers.emplace(h, std::move(bytes));
        return h;
    }

    bool UpdateBuffer(RenderHandle buffer, uint32_t offset, uint32_t size_bytes, const void* data) override
    {
        const auto it = m_buffers.find(buffer);
        if (it == m_buffers.end() || !data)
            return false;
        auto& bytes = it->second;
        if (offset > bytes.size() || size_bytes > bytes.size() - offset)
            return false;
        std::memcpy(bytes.data() + offset, data, size_bytes);
        return true;
    }

    void DestroyBuffer(RenderHandle buffer) override { m_buffers.erase(buffer); }

    RenderHandle CreateTexture(const RenderTextureDesc& desc) override { return CreateImage(m_textures, desc); }
    void DestroyTexture(RenderHandle texture) override { m_textures.erase(texture); }
    RenderHandle CreateRenderTarget(const RenderTextureDesc& desc) override { return CreateImage(m_targets, desc); }
    void DestroyRenderTarget(RenderHandle target) override { m_targets.erase(target); }

    std::unique_ptr<IImGuiRender> CreateImGuiRender() override { return std::make_unique<NullImGuiRender>(); }

    NullBackendStats Stats() const noexcept
    {
        NullBackendStats s = m_stats;
        s.live_buffers = static_cast<uint32_t>(m_buffers.size());
        s.live_textures = static_cast<uint32_t>(m_textures.size());
        s.live_render_targets = static_cast<uint32_t>(m_targets.size());
        return s;
    }

private:
    using ImageMap = std::unordered_map<RenderHandle, RenderTextureDesc>;

    RenderHandle NextHandle() noexcept
    {
        if (++m_next_handle == INVALID_RENDER_HANDLE)
            ++m_next_handle;
        return m_next_handle;
    }

    RenderHandle CreateImage(ImageMap& map, const RenderTextureDesc& desc)
    {
        if (!m_created || desc.width == 0 || desc.height == 0 || desc.mip_levels == 0)
            return INVALID_RENDER_HANDLE;
        const RenderHandle h = NextHandle();
        map.emplace(h, desc);
        return h;
    }

    bool m_created{};
    bool m_in_frame{};
    uint32_t m_width{};
    uint32_t m_height{};
    RenderHandle m_next_handle{INVALID_RENDER_HANDLE};
    ColorGrading m_grading{};
    NullBackendStats m_stats{};
    std::unordered_map<RenderHandle, std::vector<uint8_t>> m_buffers;
    ImageMap m_textures;
    ImageMap m_targets;
};

class NullRendererModule final : public RendererModule
{
public:
    const xr_vector<std::pair<pcstr, int>>& ObtainSupportedModes() override
    {
        if (m_modes.empty())
            m_modes.emplace_back(RENDERER_NULL_MODE, 0);
        return m_modes;
    }

    bool CheckGameRequirements() override { return true; } // no shaders, no GPU
    void SetupEnv(pcstr) override {}
    void ClearEnv() override
    {
        m_render.ReleaseResources();
        m_modes.clear();
    }
    IRenderBackend* GetRenderBackend() noexcept override { return &m_backend; }
    void BindEngineHost(IRenderEngineHost* host) noexcept override { m_render.BindHost(host); }
    RendererModuleServices GetServices() noexcept override
    {
        RendererModuleServices services;
        services.render = &m_render;
        services.factory = &m_factory;
        services.draw_utils = &m_draw_utils;
        services.ui = &m_ui_render;
#ifdef DEBUG
        services.debug = &m_debug_render;
#endif
        return services;
    }

private:
    xr_vector<std::pair<pcstr, int>> m_modes;
    RenderBackendNull m_backend;
    NullRender m_render;
    NullRenderFactory m_factory;
    NullDrawUtils m_draw_utils;
    NullUIRender m_ui_render;
#ifdef DEBUG
    NullDebugRender m_debug_render;
#endif
};
} // namespace

std::unique_ptr<IRenderBackend> CreateNullRenderBackend()
{
    return std::make_unique<RenderBackendNull>();
}

NullBackendStats GetNullBackendStats(const IRenderBackend& backend) noexcept
{
    if (const auto* null_backend = dynamic_cast<const RenderBackendNull*>(&backend))
        return null_backend->Stats();
    return {};
}

RendererModule* GetNullRendererModule()
{
    static NullRendererModule s_module;
    return &s_module;
}
} // namespace xray::render
