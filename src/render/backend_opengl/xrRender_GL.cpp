#include "stdafx.h"

#include "shared/dxRenderFactory.h"
#include "shared/dxUIRender.h"
#include "shared/dxDebugRender.h"
#include "shared/D3DUtils.h"

#include "Include/xrRender/xrRender.h"
#include "render/IRenderBackend.hpp"

namespace xray::render::RENDER_NAMESPACE
{
IRenderBackend& GetRenderBackendGL(); // RenderBackendGL.cpp

IRenderEngineHost* g_engine_host = nullptr;
RenderDeviceState* g_device_state = nullptr;

constexpr pcstr RENDERER_R2_MODE = "renderer_r2";     // id 2
constexpr pcstr RENDERER_R2_5_MODE = "renderer_r2.5"; // id 3
constexpr pcstr RENDERER_R3_MODE = "renderer_r3";     // id 4
constexpr pcstr RENDERER_R4_MODE = "renderer_r4";     // id 5
constexpr pcstr RENDERER_RGL_MODE = "renderer_rgl";   // id 6

class RGLRendererModule final : public RendererModule
{
    xr_vector<std::pair<pcstr, int>> modes;

public:
    bool CheckCanAddMode() const
    {
        // don't duplicate
        if (!modes.empty())
        {
            return false;
        }
        return xrRender_test_hw();
    }

    const xr_vector<std::pair<pcstr, int>>& ObtainSupportedModes() override
    {
        ZoneScoped;

        if (CheckCanAddMode())
        {
            // modes.emplace_back(RENDERER_R2_MODE, 2);
            // modes.emplace_back(RENDERER_R2_5_MODE, 3);
            modes.emplace_back(RENDERER_R3_MODE, 4);
            // modes.emplace_back(RENDERER_R4_MODE, 5);
        }
        return modes;
    }

    bool CheckGameRequirements() override
    {
        // Check if shaders are available
        if (!FS.exist("$game_shaders$", RImplementation.getShaderPath()))
        {
            Log("~ No shaders found for OpenGL");
            return false;
        }
        return true;
    }

    void SetupEnv(pcstr mode) override
    {
        ZoneScoped;

        ps_r2_sun_static = false;
        ps_r2_advanced_pp = true;

        switch (strhash(mode))
        {
            // case strhash(RENDERER_R2A_MODE):
            //     //ps_r2_sun_static = true;
            //     [[fallthrough]];

        case strhash(RENDERER_R2_MODE):
            ps_r2_advanced_pp = false;
            break;

        case strhash(RENDERER_R2_5_MODE):
        case strhash(RENDERER_R3_MODE):
        case strhash(RENDERER_R4_MODE):
        case strhash(RENDERER_RGL_MODE):
            ps_r2_advanced_pp = true;
            break;
        }

#ifdef DEBUG
        rdebug_render->Register();
#endif
        xrRender_initconsole();
        m_env_ready = true;
    }

    void ClearEnv() override
    {
        modes.clear();

#ifdef DEBUG
        if (m_env_ready)
            rdebug_render->Unregister();
#endif
        m_env_ready = false;
    }

    IRenderBackend* GetRenderBackend() noexcept override { return &GetRenderBackendGL(); }

    void BindEngineHost(IRenderEngineHost* host) noexcept override
    {
        g_engine_host = host;
        g_device_state = host ? &host->State() : nullptr;
    }

    // L3 publishes these (GEnv) after SetupEnv(); the module no longer writes engine globals.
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
    bool m_env_ready{};
} static s_rgl_module;

RendererModule* GetRendererModule()
{
    return &s_rgl_module;
}
} // namespace xray::render::RENDER_NAMESPACE

namespace xray::render
{
RendererModule* GetOpenGLRendererModule()
{
    return RENDER_NAMESPACE::GetRendererModule();
}
} // namespace xray::render
