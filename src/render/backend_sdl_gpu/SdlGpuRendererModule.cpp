#include "stdafx.h"

#include "shared/dxRenderFactory.h"
#include "shared/dxUIRender.h"
#include "shared/dxDebugRender.h"
#include "shared/D3DUtils.h"

#include "Include/xrRender/xrRender.h"
#include "render/RenderBackendSdlGpu.hpp"
#include "render/backend_sdl_gpu/SdlGpuBackend.hpp"

namespace xray::render::RENDER_NAMESPACE
{
IRenderEngineHost* g_engine_host = nullptr;
RenderDeviceState* g_device_state = nullptr;

namespace
{
class SdlGpuRendererModule final : public RendererModule
{
public:
    const xr_vector<std::pair<pcstr, int>>& ObtainSupportedModes() override
    {
        if (m_modes.empty())
            m_modes.emplace_back(RENDERER_SDL_GPU_MODE, 1);
        return m_modes;
    }

    bool CheckGameRequirements() override
    {
        if (xr_FS && FS.path_exist("$game_shaders$"))
        {
            if (!FS.exist("$game_shaders$", RImplementation.getShaderPath()))
            {
                Log("~ No shaders found for SDL_GPU");
                return false;
            }
        }
        return true;
    }

    void SetupEnv(pcstr /*mode*/) override
    {
        ZoneScoped;

        ps_r2_sun_static = false;
        ps_r2_advanced_pp = true;

        if (g_engine_host)
        {
#ifdef DEBUG
            rdebug_render->Register();
#endif
            xrRender_initconsole();
        }
        m_env_ready = true;
    }

    void ClearEnv() override
    {
        m_modes.clear();
#ifdef DEBUG
        if (m_env_ready && g_engine_host)
            rdebug_render->Unregister();
#endif
        m_env_ready = false;
    }

    IRenderBackend* GetRenderBackend() noexcept override { return &GetModuleRenderBackendSdlGpu(); }

    void BindEngineHost(IRenderEngineHost* host) noexcept override
    {
        g_engine_host = host;
        g_device_state = host ? &host->State() : nullptr;
    }

    RendererModuleServices GetServices() noexcept override
    {
        if (!m_env_ready)
            return {};
        RendererModuleServices services;
        services.render = &RImplementation;
        services.factory = &RenderFactoryImpl;
        services.draw_utils = &DUImpl;
        services.ui = &UIRenderImpl;
#ifdef DEBUG
        services.debug = &DebugRenderImpl;
#endif
        return services;
    }

private:
    xr_vector<std::pair<pcstr, int>> m_modes;
    bool m_env_ready{};
};
} // namespace

RendererModule* GetRendererModule()
{
    static SdlGpuRendererModule s_module;
    return &s_module;
}
} // namespace xray::render::RENDER_NAMESPACE

namespace xray::render
{
RendererModule* GetSdlGpuRendererModule()
{
    return RENDER_NAMESPACE::GetRendererModule();
}
} // namespace xray::render
