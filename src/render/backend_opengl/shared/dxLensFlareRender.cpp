#include "stdafx.h"
#include "dxLensFlareRender.h"
#define MAX_Flares 24

namespace xray::render::RENDER_NAMESPACE
{
void dxFlareRender::Copy(IFlareRender& _in)
{
    *this = *(dxFlareRender*)&_in;
}
void dxFlareRender::CreateShader(LPCSTR sh_name, LPCSTR tex_name)
{
    if (tex_name && tex_name[0])
        hShader.create(sh_name, tex_name);
}

void dxFlareRender::DestroyShader()
{
    hShader.destroy();
}
void dxLensFlareRender::Copy(ILensFlareRender& _in)
{
    *this = *(dxLensFlareRender*)&_in;
}
void dxLensFlareRender::Render(const LensFlareQuad* quads, u32 count)
{
    count = std::min<u32>(count, MAX_Flares);
    if (!count)
        return;

    u32 VS_Offset;
    FVF::LIT* pv = (FVF::LIT*)RImplementation.Vertex.Lock(count * 4, hGeom.stride(), VS_Offset);
    for (u32 i = 0; i < count; ++i)
    {
        const LensFlareQuad& q = quads[i];
        pv->set(q.corners[0].x, q.corners[0].y, q.corners[0].z, q.color, 0, 0);
        pv++;
        pv->set(q.corners[1].x, q.corners[1].y, q.corners[1].z, q.color, 0, 1);
        pv++;
        pv->set(q.corners[2].x, q.corners[2].y, q.corners[2].z, q.color, 1, 0);
        pv++;
        pv->set(q.corners[3].x, q.corners[3].y, q.corners[3].z, q.color, 1, 1);
        pv++;
    }
    RImplementation.Vertex.Unlock(count * 4, hGeom.stride());

    RCache.set_xform_world(Fidentity);
    RCache.set_Geometry(hGeom);
    for (u32 i = 0; i < count; i++)
    {
        if (!quads[i].flare)
            continue;
        ref_shader& shader = static_cast<dxFlareRender*>(quads[i].flare)->hShader;
        if (shader)
        {
            RCache.set_Shader(shader);
            RCache.Render(D3DPT_TRIANGLELIST, i * 4 + VS_Offset, 0, 4, 0, 2);
        }
    }
}

void dxLensFlareRender::OnDeviceCreate()
{
    hGeom.create(FVF::F_LIT, RImplementation.Vertex.Buffer(), RImplementation.QuadIB);
}
void dxLensFlareRender::OnDeviceDestroy()
{
    hGeom.destroy();
}
} // namespace xray::render::RENDER_NAMESPACE
