#pragma once

#include "Include/xrRender/FontRender.h"

namespace xray::render::RENDER_NAMESPACE
{
class dxFontRender : public IFontRender
{
public:
    dxFontRender() = default;
    ~dxFontRender() override;

    void Initialize(cpcstr cShader, cpcstr cTexture) override;
    bool InitializeDynamicAtlas(cpcstr cShader, cpcstr debugName, u32 width, u32 height) override;
    void UploadDynamicAtlas(u32 width, u32 height, const u8* r8_coverage) override;
    void SetShader() override;
    Ivector2 GetTextureSize() override;
    void DrawQuads(const FontVertex* vertices, u32 count) override;

private:
    void DestroyDynamicAtlas();

    ref_shader pShader;
    ref_geom pGeom;
    ref_texture m_dynamic_tex;
    u32 m_dyn_w{};
    u32 m_dyn_h{};
};
} // namespace xray::render::RENDER_NAMESPACE
