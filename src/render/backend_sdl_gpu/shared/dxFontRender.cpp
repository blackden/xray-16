#include "stdafx.h"

#include "dxFontRender.h"

namespace xray::render::RENDER_NAMESPACE
{
dxFontRender::~dxFontRender()
{
    pShader.destroy();
    pGeom.destroy();
}

void dxFontRender::Initialize(cpcstr cShader, cpcstr cTexture)
{
    pShader.create(cShader, cTexture);
    pGeom.create(FVF::F_TL, RImplementation.Vertex.Buffer(), RImplementation.QuadIB);
}

void dxFontRender::SetShader()
{
    VERIFY(RDevice().is_rendering);
    if (pShader)
        RCache.set_Shader(pShader);
}

Ivector2 dxFontRender::GetTextureSize()
{
    R_ASSERT(pShader);
    R_constant* C = RCache.get_c(c_sbase)._get(); // get sampler
    CTexture* T = RCache.get_ActiveTexture(C ? C->samp.index : 0);
    R_ASSERT(T);
    return {(int)T->get_Width(), (int)T->get_Height()};
}

void dxFontRender::DrawQuads(const FontVertex* vertices, u32 count)
{
    if (!count)
        return;

    u32 vOffset;
    FVF::TL* v = (FVF::TL*)RImplementation.Vertex.Lock(count, pGeom.stride(), vOffset);
    for (u32 i = 0; i < count; ++i)
        v[i].set(vertices[i].x, vertices[i].y, vertices[i].color, vertices[i].u, vertices[i].v);
    RImplementation.Vertex.Unlock(count, pGeom.stride());

    RCache.set_Geometry(pGeom);
    RCache.Render(D3DPT_TRIANGLELIST, vOffset, 0, count, 0, count / 2);
}
} // namespace xray::render::RENDER_NAMESPACE
