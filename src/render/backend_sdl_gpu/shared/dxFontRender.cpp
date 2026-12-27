#include "stdafx.h"

#include "dxFontRender.h"

#include <atomic>

namespace xray::render::RENDER_NAMESPACE
{
namespace
{
std::atomic<u32> g_ttf_atlas_counter{0};
} // namespace

void dxFontRender::DestroyDynamicAtlas()
{
    if (!m_dynamic_tex)
        return;
    if (SDL_GPUDevice* dev = HW.GetGpuDevice())
        SDL_WaitForGPUIdle(dev);
    pShader.destroy();
    m_dynamic_tex.destroy();
    m_dyn_w = 0;
    m_dyn_h = 0;
}

dxFontRender::~dxFontRender()
{
    DestroyDynamicAtlas();
    pShader.destroy();
    pGeom.destroy();
}

void dxFontRender::Initialize(cpcstr cShader, cpcstr cTexture)
{
    DestroyDynamicAtlas();
    pShader.create(cShader, cTexture);
    pGeom.create(FVF::F_TL, RImplementation.Vertex.Buffer(), RImplementation.QuadIB);
}

bool dxFontRender::InitializeDynamicAtlas(cpcstr /*cShader*/, cpcstr debugName, u32 width, u32 height)
{
    DestroyDynamicAtlas();

    SDL_GPUDevice* dev = HW.GetGpuDevice();
    if (!dev || width == 0 || height == 0)
        return false;

    if (!SDL_GPUTextureSupportsFormat(dev, SDL_GPU_TEXTUREFORMAT_R8_UNORM, SDL_GPU_TEXTURETYPE_2D,
                                      SDL_GPU_TEXTUREUSAGE_SAMPLER))
        return false;

    string64 user_tex;
    xr_sprintf(user_tex, sizeof(user_tex), "$user$ttf_atlas_%u", g_ttf_atlas_counter.fetch_add(1u));

    SDL_GPUTextureCreateInfo ci{};
    ci.type = SDL_GPU_TEXTURETYPE_2D;
    ci.format = SDL_GPU_TEXTUREFORMAT_R8_UNORM;
    ci.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    ci.width = width;
    ci.height = height;
    ci.layer_count_or_depth = 1;
    ci.num_levels = 1;
    ci.sample_count = SDL_GPU_SAMPLECOUNT_1;

    SDL_GPUTexture* surf = SDL_CreateGPUTexture(dev, &ci);
    if (!surf)
    {
        Msg("! [sdl][gpu][error]: SDL_CreateGPUTexture(%ux%u R8_UNORM) failed for %s: %s", width, height,
            debugName ? debugName : user_tex, SDL_GetError());
        return false;
    }

    SDL_SetGPUTextureName(dev, surf, (debugName && debugName[0]) ? debugName : user_tex);
    HW.RegisterTextureMeta(surf, SdlGpuTextureMeta{ci.format, ci.type, width, height, false});

    m_dynamic_tex.create(user_tex);
    if (!m_dynamic_tex)
    {
        HW.UnregisterTextureMeta(surf);
        SDL_ReleaseGPUTexture(dev, surf);
        return false;
    }

    m_dynamic_tex->surface_set(surf);
    m_dynamic_tex->size_set(width, height);
    m_dynamic_tex->flags.bUser = true;
    m_dynamic_tex->flags.bLoaded = true;
    m_dynamic_tex->PostLoad();
    m_dyn_w = width;
    m_dyn_h = height;

    // Always bind hud\font (reads .rrrr coverage from R8_UNORM; font2.ps reads .rgba).
    pShader.create("hud\\font", user_tex);
    if (!pShader)
    {
        DestroyDynamicAtlas();
        return false;
    }

    pGeom.create(FVF::F_TL, RImplementation.Vertex.Buffer(), RImplementation.QuadIB);
    return true;
}

void dxFontRender::UploadDynamicAtlas(u32 width, u32 height, const u8* r8_coverage)
{
    if (!m_dynamic_tex || !r8_coverage || width != m_dyn_w || height != m_dyn_h || width == 0 || height == 0)
        return;

    SDL_GPUTexture* surf = m_dynamic_tex->surface_get();
    if (!surf)
        return;

    HW.Tape().QueueTextureUpload(surf, width, height, 1, 0, 0, r8_coverage, width * height, false);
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
