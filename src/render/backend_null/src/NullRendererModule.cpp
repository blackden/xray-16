#include "render/RenderBackendNull.hpp"

#include "NullServices.hpp"

namespace xray::render
{
namespace
{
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
    IRenderBackend* GetRenderBackend() noexcept override { return m_backend.get(); }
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
    std::unique_ptr<IRenderBackend> m_backend{CreateNullRenderBackend()};
    NullRender m_render;
    NullRenderFactory m_factory;
    NullDrawUtils m_draw_utils;
    NullUIRender m_ui_render;
#ifdef DEBUG
    NullDebugRender m_debug_render;
#endif
};
} // namespace

RendererModule* GetNullRendererModule()
{
    static NullRendererModule s_module;
    return &s_module;
}
} // namespace xray::render
