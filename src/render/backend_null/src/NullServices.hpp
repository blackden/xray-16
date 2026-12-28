#pragma once

#include "core/xrCore.h"
#include "Include/xrRender/IRender.h"

#include "Include/xrRender/DebugRender.h"
#include "Include/xrRender/DrawUtils.h"
#include "Include/xrRender/RenderFactory.h"
#include "Include/xrRender/UIRender.h"

#include <memory>

namespace xray::render
{
class IRenderEngineHost;
class NullModelPool;

class NullRenderFactory final : public IRenderFactory
{
public:
    IUISequenceVideoItem* CreateUISequenceVideoItem() override;
    void DestroyUISequenceVideoItem(IUISequenceVideoItem* pObject) override;

    IUIShader* CreateUIShader() override;
    void DestroyUIShader(IUIShader* pObject) override;

    IStatGraphRender* CreateStatGraphRender() override;
    void DestroyStatGraphRender(IStatGraphRender* pObject) override;

#ifdef DEBUG
    IObjectSpaceRender* CreateObjectSpaceRender() override;
    void DestroyObjectSpaceRender(IObjectSpaceRender* pObject) override;
#endif

    IWallMarkArray* CreateWallMarkArray() override;
    void DestroyWallMarkArray(IWallMarkArray* pObject) override;

    IEnvironmentRender* CreateEnvironmentRender() override;
    void DestroyEnvironmentRender(IEnvironmentRender* pObject) override;

    IEnvDescriptorRender* CreateEnvDescriptorRender() override;
    void DestroyEnvDescriptorRender(IEnvDescriptorRender* pObject) override;

    IRainRender* CreateRainRender() override;
    void DestroyRainRender(IRainRender* pObject) override;

    ILensFlareRender* CreateLensFlareRender() override;
    void DestroyLensFlareRender(ILensFlareRender* pObject) override;

    IImGuiRender* CreateImGuiRender() override;
    void DestroyImGuiRender(IImGuiRender* pObject) override;

    IThunderboltRender* CreateThunderboltRender() override;
    void DestroyThunderboltRender(IThunderboltRender* pObject) override;

    IThunderboltDescRender* CreateThunderboltDescRender() override;
    void DestroyThunderboltDescRender(IThunderboltDescRender* pObject) override;

    IFlareRender* CreateFlareRender() override;
    void DestroyFlareRender(IFlareRender* pObject) override;

    IFontRender* CreateFontRender() override;
    void DestroyFontRender(IFontRender* pObject) override;
};

class NullUIRender final : public IUIRender
{
public:
    void CreateUIGeom() override {}
    void DestroyUIGeom() override {}
    void SetShader(IUIShader&) override {}
    void SetAlphaRef(int) override {}
    void SetScissor(Irect* = nullptr) override {}
    void PushPoint(float, float, float, u32, float, float) override {}
    void StartPrimitive(u32, ePrimitiveType, ePointType) override {}
    void FlushPrimitive() override {}
    LPCSTR UpdateShaderName(LPCSTR, LPCSTR sh_name) override { return sh_name ? sh_name : ""; }
    void CacheSetXformWorld(const Fmatrix&) override {}
    void CacheSetCullMode(CullMode) override {}
};

class NullDrawUtils final : public CDUInterface
{
public:
    void DrawCross(const Fvector&, float, float, float, float, float, float, u32, BOOL = false) override {}
    void DrawCross(const Fvector&, float, u32, BOOL = false) override {}
    void DrawFlag(const Fvector&, float, float, float, float, u32, BOOL) override {}
    void DrawRomboid(const Fvector&, float, u32) override {}
    void DrawJoint(const Fvector&, float, u32) override {}
    void DrawSpotLight(const Fvector&, const Fvector&, float, float, u32) override {}
    void DrawDirectionalLight(const Fvector&, const Fvector&, float, float, u32) override {}
    void DrawPointLight(const Fvector&, float, u32) override {}
    void DrawSound(const Fvector&, float, u32) override {}
    void DrawLineSphere(const Fvector&, float, u32, BOOL) override {}
    void dbgDrawPlacement(const Fvector&, int, u32, LPCSTR = 0, u32 = 0xffffffff) override {}
    void dbgDrawVert(const Fvector&, u32, LPCSTR = 0) override {}
    void dbgDrawEdge(const Fvector&, const Fvector&, u32, LPCSTR = 0) override {}
    void dbgDrawFace(const Fvector&, const Fvector&, const Fvector&, u32, LPCSTR = 0) override {}
    void DrawFace(const Fvector&, const Fvector&, const Fvector&, u32, u32, BOOL, BOOL) override {}
    void DrawLine(const Fvector&, const Fvector&, u32) override {}
    void DrawLink(const Fvector&, const Fvector&, float, u32) override {}
    void DrawFaceNormal(const Fvector&, const Fvector&, const Fvector&, float, u32) override {}
    void DrawFaceNormal(const Fvector*, float, u32) override {}
    void DrawFaceNormal(const Fvector&, const Fvector&, float, u32) override {}
    void DrawSelectionBox(const Fvector&, const Fvector&, u32* = 0) override {}
    void DrawSelectionBoxB(const Fbox&, u32* = 0) override {}
    void DrawIdentSphere(BOOL, BOOL, u32, u32) override {}
    void DrawIdentSpherePart(BOOL, BOOL, u32, u32) override {}
    void DrawIdentCone(BOOL, BOOL, u32, u32) override {}
    void DrawIdentCylinder(BOOL, BOOL, u32, u32) override {}
    void DrawIdentBox(BOOL, BOOL, u32, u32) override {}
    void DrawBox(const Fvector&, const Fvector&, BOOL, BOOL, u32, u32) override {}
    void DrawAABB(const Fvector&, const Fvector&, u32, u32, BOOL, BOOL) override {}
    void DrawAABB(const Fmatrix&, const Fvector&, const Fvector&, u32, u32, BOOL, BOOL) override {}
    void DrawOBB(const Fmatrix&, const Fobb&, u32, u32) override {}
    void DrawSphere(const Fmatrix&, const Fvector&, float, u32, u32, BOOL, BOOL) override {}
    void DrawSphere(const Fmatrix&, const Fsphere&, u32, u32, BOOL, BOOL) override {}
    void DrawCylinder(const Fmatrix&, const Fvector&, const Fvector&, float, float, u32, u32, BOOL, BOOL) override {}
    void DrawCone(const Fmatrix&, const Fvector&, const Fvector&, float, float, u32, u32, BOOL, BOOL) override {}
    void DrawPlane(const Fvector&, const Fvector2&, const Fvector&, u32, u32, BOOL, BOOL, BOOL) override {}
    void DrawPlane(const Fvector&, const Fvector&, const Fvector2&, u32, u32, BOOL, BOOL, BOOL) override {}
    void DrawRectangle(const Fvector&, const Fvector&, const Fvector&, u32, u32, BOOL, BOOL) override {}
    void DrawGrid() override {}
    void DrawPivot(const Fvector&, float = 5.f) override {}
    void DrawAxis(const Fmatrix&) override {}
    void DrawObjectAxis(const Fmatrix&, float, BOOL) override {}
    void DrawSelectionRect(const Ivector2&, const Ivector2&) override {}
    void DrawIndexedPrimitive(int, u32, const Fvector&, const Fvector*, const u32&, const u32*, const u32&, const u32&,
                              float = 1.0f) override
    {
    }
    void OutText(const Fvector&, LPCSTR, u32 = 0xFF000000, u32 = 0xFF909090) override {}
    void OnDeviceDestroy() override {}
};

#ifdef DEBUG
class NullDebugRender final : public IDebugRender
{
public:
    void Render() override {}
    void add_lines(Fvector const*, u32 const&, u16 const*, u32 const&, u32 const&) override {}
    void NextSceneMode() override {}
    void ZEnable(bool) override {}
    void OnFrameEnd() override {}
    void SetShader(const debug_shader&) override {}
    void CacheSetXformWorld(const Fmatrix&) override {}
    void CacheSetCullMode(CullMode) override {}
    void SetAmbient(u32) override {}
    void SetDebugShader(dbgShaderHandle) override {}
    void DestroyDebugShader(dbgShaderHandle) override {}
    void dbg_DrawTRI(Fmatrix&, Fvector&, Fvector&, Fvector&, u32) override {}
};
#endif

class NullRender final : public IRender
{
public:
    NullRender();
    ~NullRender() override;

    void BindHost(IRenderEngineHost* host) noexcept { m_host = host; }
    void ReleaseResources();

    GenerationLevel GetGeneration() const override { return GENERATION_R2; }
    BackendAPI GetBackendAPI() const override { return BackendAPI::OpenGL; }

    bool is_sun_static() override { return true; }
    u32 get_dx_level() override { return 0; }

    void create() override {}
    void destroy() override {}
    void reset_begin() override {}
    void reset_end() override {}

    void level_Load(IReader*) override {}
    void level_Unload() override {}

    HRESULT shader_compile(pcstr, IReader*, pcstr, pcstr, u32, void*&) override { return -1; }

    void DumpStatistics(IGameFont&, IPerformanceAlert*) override {}

    pcstr getShaderPath() override { return ""; }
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

    IRender_ObjectSpecific* ros_create(IRenderable* parent) override;
    void ros_destroy(IRender_ObjectSpecific*&) override;

    IRender_Light* light_create() override;
    void light_destroy(IRender_Light*) override {}
    IRender_Glow* glow_create() override;
    void glow_destroy(IRender_Glow*) override {}

    IRenderVisual* model_CreateParticles(pcstr name) override;
    IRenderVisual* model_Create(pcstr name, IReader* data = 0) override;
    IRenderVisual* model_CreateChild(pcstr name, IReader* data) override;
    IRenderVisual* model_Duplicate(IRenderVisual* V) override;
    void model_Delete(IRenderVisual*& V, bool bDiscard = false) override;
    void model_Logging(bool) override {}
    void models_Prefetch() override {}
    void models_Clear(bool b_complete) override;

    bool occ_visible(vis_data&) override { return false; }
    bool occ_visible(Fbox&) override { return false; }
    bool occ_visible(sPoly&) override { return false; }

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

    void OnDeviceDestroy(bool) override;
    void Destroy() override;
    void Reset(SDL_Window*, u32& dwWidth, u32& dwHeight, float& fWidth_2, float& fHeight_2) override;

    void ObtainRequiredWindowFlags(u32&) override {}
    void SetupStates() override {}
    void OnDeviceCreate(pcstr) override {}
    void Create(SDL_Window*, u32&, u32&, float&, float&) override;

    void overdrawBegin() override {}
    void overdrawEnd() override {}

    void DeferredLoad(bool) override {}
    void ResourcesDeferredUpload() override {}
    void ResourcesDeferredUnload() override {}
    void ResourcesGetMemoryUsage(u32& m_base, u32& c_base, u32& m_lmaps, u32& c_lmaps) override
    {
        m_base = 0;
        c_base = 0;
        m_lmaps = 0;
        c_lmaps = 0;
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

    [[nodiscard]] xray::render::RenderLoadStats GetLoadStats() const override { return {}; }
    void ResetLoadStats() override {}

private:
    NullModelPool& EnsurePool();

    IRenderEngineHost* m_host{nullptr};
    RenderContext m_context{PrimaryContext};
    std::unique_ptr<NullModelPool> m_pool;
};
} // namespace xray::render
