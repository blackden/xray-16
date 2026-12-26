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
    void SetShader() override;
    Ivector2 GetTextureSize() override;
    void DrawQuads(const FontVertex* vertices, u32 count) override;

private:
    ref_shader pShader;
    ref_geom pGeom;
};
} // namespace xray::render::RENDER_NAMESPACE
