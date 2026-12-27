#include "NullServices.hpp"
#include "NullVisuals.hpp"

#ifndef RENDER_NAMESPACE
#define RENDER_NAMESPACE render_null
#endif

#include "Include/xrRender/EnvironmentRender.h"
#include "Include/xrRender/FactoryPtr.h"
#include "Include/xrRender/FontRender.h"
#include "Include/xrRender/ImGuiRender.h"
#include "Include/xrRender/LensFlareRender.h"
#include "Include/xrRender/ObjectSpaceRender.h"
#include "Include/xrRender/RainRender.h"
#include "Include/xrRender/StatGraphRender.h"
#include "Include/xrRender/ThunderboltDescRender.h"
#include "Include/xrRender/ThunderboltRender.h"
#include "Include/xrRender/UISequenceVideoItem.h"
#include "Include/xrRender/UIShader.h"
#include "Include/xrRender/WallMarkArray.h"
#include "Include/xrRender/particles_systems_library_interface.hpp"

namespace xray::render
{
namespace
{
class NullLight final : public IRender_Light
{
public:
    void set_type(LT type) override { m_type = type; }
    void set_active(bool a) override { m_active = a; }
    bool get_active() override { return m_active; }
    void set_shadow(bool) override {}
    void set_volumetric(bool) override {}
    void set_volumetric_quality(float) override {}
    void set_volumetric_intensity(float) override {}
    void set_volumetric_distance(float) override {}
    void set_position(const Fvector&) override {}
    void set_rotation(const Fvector&, const Fvector&) override {}
    void set_cone(float) override {}
    void set_range(float) override {}
    void set_virtual_size(float) override {}
    void set_texture(pcstr) override {}
    void set_color(const Fcolor&) override {}
    void set_color(float, float, float) override {}
    void set_hud_mode(bool b) override { m_hud_mode = b; }
    bool get_hud_mode() override { return m_hud_mode; }

private:
    LT m_type{POINT};
    bool m_active{false};
    bool m_hud_mode{false};
};

class NullGlow final : public IRender_Glow
{
public:
    void set_active(bool a) override { m_active = a; }
    bool get_active() override { return m_active; }
    void set_position(const Fvector&) override {}
    void set_direction(const Fvector&) override {}
    void set_radius(float) override {}
    void set_texture(pcstr) override {}
    void set_color(const Fcolor&) override {}
    void set_color(float, float, float) override {}

private:
    bool m_active{false};
};

class NullObjectSpecific final : public IRender_ObjectSpecific
{
public:
    void force_mode(u32) override {}
    float get_luminocity() override { return 0.5f; }
    float get_luminocity_hemi() override { return 0.5f; }
    float* get_luminocity_hemi_cube() override { return m_hemi_cube; }

private:
    float m_hemi_cube[6]{0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f};
};

class NullUISequenceVideoItem final : public IUISequenceVideoItem
{
public:
    void Copy(IUISequenceVideoItem&) override {}
    bool HasTexture() override { return false; }
    void CaptureTexture() override {}
    void ResetTexture() override {}
    BOOL video_IsPlaying() override { return FALSE; }
    void video_Sync(u32) override {}
    void video_Play(BOOL, u32 = 0xFFFFFFFF) override {}
    void video_Stop() override {}
};

class NullUIShader final : public IUIShader
{
public:
    void Copy(IUIShader& in) override
    {
        const auto& other = static_cast<const NullUIShader&>(in);
        m_inited = other.m_inited;
        m_shader = other.m_shader;
        m_texture = other.m_texture;
    }
    void create(LPCSTR sh, LPCSTR tex = nullptr) override
    {
        m_inited = true;
        m_shader = sh ? sh : "";
        m_texture = tex ? tex : "";
    }
    bool inited() override { return m_inited; }
    void destroy() override
    {
        m_inited = false;
        m_shader = "";
        m_texture = "";
    }
    bool operator==(const IUIShader& other) const override
    {
        const auto& o = static_cast<const NullUIShader&>(other);
        return m_inited == o.m_inited && m_shader == o.m_shader && m_texture == o.m_texture;
    }
    bool GetBaseTextureResolution(Fvector2& res) override
    {
        res.set(256.f, 256.f);
        return true;
    }
    xrImTextureData GetImGuiTextureId() override { return {}; }

private:
    bool m_inited{false};
    shared_str m_shader;
    shared_str m_texture;
};

class NullStatGraphRender final : public IStatGraphRender
{
public:
    void Copy(IStatGraphRender&) override {}
    void OnDeviceCreate() override {}
    void OnDeviceDestroy() override {}
    void OnRender(StatGraphData&) override {}
};

#ifdef DEBUG
class NullObjectSpaceRender final : public IObjectSpaceRender
{
public:
    void Copy(IObjectSpaceRender&) override {}
    void SetShader() override {}
    void dbgRender() override {}
    void dbgReserveSphere(size_t) override {}
    void dbgAddSphere(const Fsphere&, u32) override {}
};
#endif

class NullWallMarkArray final : public IWallMarkArray
{
public:
    void Copy(IWallMarkArray& in) override
    {
        const auto& other = static_cast<const NullWallMarkArray&>(in);
        m_empty = other.m_empty;
    }
    void AppendMark(LPCSTR) override { m_empty = false; }
    void clear() override { m_empty = true; }
    bool empty() override { return m_empty; }
    wm_shader GenerateWallmark() override { return wm_shader{}; }

private:
    bool m_empty{true};
};

class NullFlareRender final : public IFlareRender
{
public:
    void Copy(IFlareRender&) override {}
    void CreateShader(LPCSTR, LPCSTR) override {}
    void DestroyShader() override {}
};

class NullThunderboltDescRender final : public IThunderboltDescRender
{
public:
    void Copy(IThunderboltDescRender&) override {}
    void CreateModel(LPCSTR) override {}
    void DestroyModel() override {}
};

class NullThunderboltRender final : public IThunderboltRender
{
public:
    void Copy(IThunderboltRender&) override {}
    void Render(const ThunderboltFrame&) override {}
};

class NullLensFlareRender final : public ILensFlareRender
{
public:
    void Copy(ILensFlareRender&) override {}
    void Render(const LensFlareQuad*, u32) override {}
    void OnDeviceCreate() override {}
    void OnDeviceDestroy() override {}
};

class NullFactoryImGuiRender final : public IImGuiRender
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

class NullRainRender final : public IRainRender
{
public:
    void Copy(IRainRender&) override {}
    void Render(RainState&) override {}
    const Fsphere& GetDropBounds() const override
    {
        static const Fsphere s_bounds{{0.f, 0.f, 0.f}, 1.f};
        return s_bounds;
    }
};

class NullEnvDescriptorRender final : public IEnvDescriptorRender
{
public:
    void Copy(IEnvDescriptorRender&) override {}
    void OnDeviceCreate(const EnvDescriptorData&) override {}
    void OnDeviceDestroy() override {}
};

class NullParticlesLibrary final : public particles_systems::library_interface
{
public:
    particles_systems::PS::CPGDef const* const* particles_group_begin() const override { return nullptr; }
    particles_systems::PS::CPGDef const* const* particles_group_end() const override { return nullptr; }
    void particles_group_next(particles_systems::PS::CPGDef const* const*& iterator) const override
    {
        iterator = nullptr;
    }
    shared_str const& particles_group_id(particles_systems::PS::CPGDef const&) const override
    {
        static const shared_str s_empty{};
        return s_empty;
    }
};

class NullEnvironmentRender final : public IEnvironmentRender
{
public:
    void Copy(IEnvironmentRender&) override {}
    void RenderSky(IEnvironmentSource&) override {}
    void RenderClouds(IEnvironmentSource&) override {}
    void OnDeviceCreate() override {}
    void OnDeviceDestroy() override {}
    void Clear() override {}
    void lerp(IEnvDescriptorRender*, IEnvDescriptorRender*) override {}
    particles_systems::library_interface const& particles_systems_library() override
    {
        static const NullParticlesLibrary s_library;
        return s_library;
    }
};

class NullFontRender final : public IFontRender
{
public:
    void Initialize(cpcstr, cpcstr) override { m_size = {256, 256}; }
    bool InitializeDynamicAtlas(cpcstr, cpcstr, u32 width, u32 height) override
    {
        if (width == 0 || height == 0)
            return false;
        m_size = {static_cast<int>(width), static_cast<int>(height)};
        return true;
    }
    void UploadDynamicAtlas(u32, u32, const u8*) override {}
    void SetShader() override {}
    Ivector2 GetTextureSize() override { return m_size; }
    void DrawQuads(const FontVertex*, u32) override {}

private:
    Ivector2 m_size{256, 256};
};
} // namespace

// --- NullRenderFactory -------------------------------------------------------------------------

IUISequenceVideoItem* NullRenderFactory::CreateUISequenceVideoItem()
{
    return xr_new<NullUISequenceVideoItem>();
}
void NullRenderFactory::DestroyUISequenceVideoItem(IUISequenceVideoItem* p)
{
    xr_delete(p);
}

IUIShader* NullRenderFactory::CreateUIShader()
{
    return xr_new<NullUIShader>();
}
void NullRenderFactory::DestroyUIShader(IUIShader* p)
{
    xr_delete(p);
}

IStatGraphRender* NullRenderFactory::CreateStatGraphRender()
{
    return xr_new<NullStatGraphRender>();
}
void NullRenderFactory::DestroyStatGraphRender(IStatGraphRender* p)
{
    xr_delete(p);
}

#ifdef DEBUG
IObjectSpaceRender* NullRenderFactory::CreateObjectSpaceRender()
{
    return xr_new<NullObjectSpaceRender>();
}
void NullRenderFactory::DestroyObjectSpaceRender(IObjectSpaceRender* p)
{
    xr_delete(p);
}
#endif

IWallMarkArray* NullRenderFactory::CreateWallMarkArray()
{
    return xr_new<NullWallMarkArray>();
}
void NullRenderFactory::DestroyWallMarkArray(IWallMarkArray* p)
{
    xr_delete(p);
}

IEnvironmentRender* NullRenderFactory::CreateEnvironmentRender()
{
    return xr_new<NullEnvironmentRender>();
}
void NullRenderFactory::DestroyEnvironmentRender(IEnvironmentRender* p)
{
    xr_delete(p);
}

IEnvDescriptorRender* NullRenderFactory::CreateEnvDescriptorRender()
{
    return xr_new<NullEnvDescriptorRender>();
}
void NullRenderFactory::DestroyEnvDescriptorRender(IEnvDescriptorRender* p)
{
    xr_delete(p);
}

IRainRender* NullRenderFactory::CreateRainRender()
{
    return xr_new<NullRainRender>();
}
void NullRenderFactory::DestroyRainRender(IRainRender* p)
{
    xr_delete(p);
}

ILensFlareRender* NullRenderFactory::CreateLensFlareRender()
{
    return xr_new<NullLensFlareRender>();
}
void NullRenderFactory::DestroyLensFlareRender(ILensFlareRender* p)
{
    xr_delete(p);
}

IImGuiRender* NullRenderFactory::CreateImGuiRender()
{
    return xr_new<NullFactoryImGuiRender>();
}
void NullRenderFactory::DestroyImGuiRender(IImGuiRender* p)
{
    xr_delete(p);
}

IThunderboltRender* NullRenderFactory::CreateThunderboltRender()
{
    return xr_new<NullThunderboltRender>();
}
void NullRenderFactory::DestroyThunderboltRender(IThunderboltRender* p)
{
    xr_delete(p);
}

IThunderboltDescRender* NullRenderFactory::CreateThunderboltDescRender()
{
    return xr_new<NullThunderboltDescRender>();
}
void NullRenderFactory::DestroyThunderboltDescRender(IThunderboltDescRender* p)
{
    xr_delete(p);
}

IFlareRender* NullRenderFactory::CreateFlareRender()
{
    return xr_new<NullFlareRender>();
}
void NullRenderFactory::DestroyFlareRender(IFlareRender* p)
{
    xr_delete(p);
}

IFontRender* NullRenderFactory::CreateFontRender()
{
    return xr_new<NullFontRender>();
}
void NullRenderFactory::DestroyFontRender(IFontRender* p)
{
    xr_delete(p);
}

// --- NullRender --------------------------------------------------------------------------------

NullRender::NullRender() = default;
NullRender::~NullRender() = default;

NullModelPool& NullRender::EnsurePool()
{
    if (!m_pool)
        m_pool = std::make_unique<NullModelPool>(&m_host);
    return *m_pool;
}

void NullRender::ReleaseResources()
{
    if (m_pool)
    {
        m_pool->Destroy();
        m_pool.reset();
    }
}

IRender_ObjectSpecific* NullRender::ros_create(IRenderable*)
{
    return xr_new<NullObjectSpecific>();
}

void NullRender::ros_destroy(IRender_ObjectSpecific*& p)
{
    xr_delete(p);
}

IRender_Light* NullRender::light_create()
{
    return xr_new<NullLight>();
}

IRender_Glow* NullRender::glow_create()
{
    return xr_new<NullGlow>();
}

IRenderVisual* NullRender::model_CreateParticles(pcstr name)
{
    return EnsurePool().CreateParticles(name);
}

IRenderVisual* NullRender::model_Create(pcstr name, IReader* data)
{
    return EnsurePool().Create(name, data);
}

IRenderVisual* NullRender::model_CreateChild(pcstr name, IReader* data)
{
    return EnsurePool().CreateChild(name, data);
}

IRenderVisual* NullRender::model_Duplicate(IRenderVisual* v)
{
    return EnsurePool().Duplicate(v);
}

void NullRender::model_Delete(IRenderVisual*& v, bool b_discard)
{
    if (!v)
        return;
    EnsurePool().Delete(v, b_discard);
}

void NullRender::models_Clear(bool b_complete)
{
    if (m_pool)
        m_pool->Clear(b_complete);
}

void NullRender::Create(SDL_Window*, u32& dwWidth, u32& dwHeight, float& fWidth_2, float& fHeight_2)
{
    if (dwWidth == 0)
        dwWidth = 1280u;
    if (dwHeight == 0)
        dwHeight = 720u;
    fWidth_2 = float(dwWidth) * 0.5f;
    fHeight_2 = float(dwHeight) * 0.5f;
    EnsurePool();
}

void NullRender::Reset(SDL_Window*, u32& dwWidth, u32& dwHeight, float& fWidth_2, float& fHeight_2)
{
    if (dwWidth == 0)
        dwWidth = 1280u;
    if (dwHeight == 0)
        dwHeight = 720u;
    fWidth_2 = float(dwWidth) * 0.5f;
    fHeight_2 = float(dwHeight) * 0.5f;
}

void NullRender::OnDeviceDestroy(bool)
{
    ReleaseResources();
}

void NullRender::Destroy()
{
    ReleaseResources();
}
} // namespace xray::render
