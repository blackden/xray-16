#include "stdafx.h"

#include "render/RenderBackendSdlGpu.hpp"
#include "render/backend_sdl_gpu/SdlGpuBackend.hpp"

namespace xray::render::RENDER_NAMESPACE
{
IRenderEngineHost* g_engine_host = nullptr;
RenderDeviceState* g_device_state = nullptr;

namespace
{
// Minimal bootstrap IRender implementation until M5.A-7 wires `r_shared.cmake` onto backend_sdl_gpu.
class SdlGpuBootstrapRender final : public IRender
{
public:
    GenerationLevel GetGeneration() const override { return GENERATION_R2; }
    BackendAPI GetBackendAPI() const override { return BackendAPI::OpenGL; }

    bool is_sun_static() override { return false; }
    u32 get_dx_level() override { return 0; }

    void create() override {}
    void destroy() override {}
    void reset_begin() override {}
    void reset_end() override {}

    void level_Load(IReader*) override {}
    void level_Unload() override {}

    HRESULT shader_compile(pcstr, IReader*, pcstr, pcstr, u32, void*&) override { return -1; }
    void DumpStatistics(IGameFont&, IPerformanceAlert*) override {}

    pcstr getShaderPath() override { return "gpu\\"; }
    IRenderVisual* getVisual(int) override { return nullptr; }
    xrImTextureData GetImGuiTextureId(pcstr) override { return {}; }

    void add_Visual(u32, IRenderable*, IRenderVisual*, Fmatrix&) override {}
    void add_StaticWallmark(const wm_shader&, const Fvector&, float, CDB::TRI*, Fvector*) override {}
    void add_StaticWallmark(IWallMarkArray*, const Fvector&, float, CDB::TRI*, Fvector*) override {}
    void clear_static_wallmarks() override {}
    void add_SkeletonWallmark(const Fmatrix*, IKinematics*, IWallMarkArray*, const Fvector&, const Fvector&,
                              float) override
    {
    }

    IRender_ObjectSpecific* ros_create(IRenderable*) override { return nullptr; }
    void ros_destroy(IRender_ObjectSpecific*&) override {}
    IRender_Light* light_create() override { return nullptr; }
    IRender_Glow* glow_create() override { return nullptr; }

    IRenderVisual* model_CreateParticles(pcstr) override { return nullptr; }
    IRenderVisual* model_Create(pcstr, IReader* = nullptr) override { return nullptr; }
    IRenderVisual* model_CreateChild(pcstr, IReader*) override { return nullptr; }
    IRenderVisual* model_Duplicate(IRenderVisual*) override { return nullptr; }
    void model_Delete(IRenderVisual*&, bool = false) override {}
    void model_Logging(bool) override {}
    void models_Prefetch() override {}
    void models_Clear(bool) override {}

    bool occ_visible(vis_data&) override { return true; }
    bool occ_visible(Fbox&) override { return true; }
    bool occ_visible(sPoly&) override { return true; }

    void Calculate() override {}
    void Render() override {}
    void RenderMenu() override {}
    void BeforeWorldRender() override {}
    void AfterWorldRender() override {}

    void Screenshot(ScreenshotMode = SM_NORMAL, pcstr = nullptr) override {}
    void SetPostProcessParams(const SPPInfo&) override {}

    void setGamma(float) override {}
    void setBrightness(float) override {}
    void setContrast(float) override {}
    void updateGamma() override {}

    void OnDeviceDestroy(bool) override {}
    void Destroy() override {}
    void Reset(SDL_Window*, u32& dwWidth, u32& dwHeight, float& fWidth_2, float& fHeight_2) override
    {
        if (dwWidth == 0)
            dwWidth = 1280u;
        if (dwHeight == 0)
            dwHeight = 720u;
        fWidth_2 = static_cast<float>(dwWidth) * 0.5f;
        fHeight_2 = static_cast<float>(dwHeight) * 0.5f;
    }

    void ObtainRequiredWindowFlags(u32& windowFlags) override { HW.SetPrimaryAttributes(windowFlags); }
    void SetupStates() override {}
    void OnDeviceCreate(pcstr) override {}
    void Create(SDL_Window*, u32& dwWidth, u32& dwHeight, float& fWidth_2, float& fHeight_2) override
    {
        if (dwWidth == 0)
            dwWidth = 1280u;
        if (dwHeight == 0)
            dwHeight = 720u;
        fWidth_2 = static_cast<float>(dwWidth) * 0.5f;
        fHeight_2 = static_cast<float>(dwHeight) * 0.5f;
    }

    void overdrawBegin() override {}
    void overdrawEnd() override {}

    void DeferredLoad(bool) override {}
    void ResourcesDeferredUpload() override {}
    void ResourcesDeferredUnload() override {}
    void ResourcesGetMemoryUsage(u32& m_base, u32& c_base, u32& m_lmaps, u32& c_lmaps) override
    {
        m_base = c_base = m_lmaps = c_lmaps = 0;
    }
    void ResourcesDestroyNecessaryTextures() override {}
    void ResourcesStoreNecessaryTextures() override {}
    void ResourcesDumpMemoryUsage() override {}
    bool HWSupportsShaderYUV2RGB() override { return false; }

    DeviceState GetDeviceState() override { return DeviceState::Normal; }
    bool GetForceGPU_REF() override { return false; }
    u32 GetCacheStatPolys() override { return 0; }
    void OnCameraUpdated() override {}
    void Begin() override {}
    void Clear() override {}
    void End() override {}
    void ClearTarget() override {}
    void SetCacheXform(Fmatrix&, Fmatrix&) override {}
    void OnAssetsChanged() override {}

    RenderContext GetCurrentContext() const override { return m_context; }
    void MakeContextCurrent(RenderContext context) override { m_context = context; }

private:
    RenderContext m_context{PrimaryContext};
};

class SdlGpuRendererModule final : public RendererModule
{
public:
    const xr_vector<std::pair<pcstr, int>>& ObtainSupportedModes() override
    {
        if (m_modes.empty())
            m_modes.emplace_back(RENDERER_SDL_GPU_MODE, 1);
        return m_modes;
    }

    bool CheckGameRequirements() override { return true; }

    void SetupEnv(pcstr) override { m_env_ready = true; }

    void ClearEnv() override
    {
        m_modes.clear();
        m_env_ready = false;
    }

    IRenderBackend* GetRenderBackend() noexcept override { return m_backend.get(); }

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
        services.render = &m_render;
        return services;
    }

private:
    xr_vector<std::pair<pcstr, int>> m_modes;
    std::unique_ptr<IRenderBackend> m_backend{CreateSdlGpuRenderBackend()};
    SdlGpuBootstrapRender m_render;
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
