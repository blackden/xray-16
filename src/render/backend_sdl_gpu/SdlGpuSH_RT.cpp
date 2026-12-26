#include "stdafx.h"
#pragma hdrstop

#include "shared/ResourceManager.h"
#include "SdlGpuTextureUtils.hpp"

namespace xray::render::RENDER_NAMESPACE
{
CRT::~CRT()
{
    destroy();
    if (RImplementation.Resources)
        RImplementation.Resources->_DeleteRT(this);
}

void CRT::set_slice_read(int /*slice*/) {}
void CRT::set_slice_write(u32 /*context_id*/, int /*slice*/) {}

void CRT::create(LPCSTR Name, u32 w, u32 h, D3DFORMAT f, u32 SampleCount /*= 1*/, u32 /*slices_num = 1*/,
                 Flags32 /*flags = {}*/)
{
    if (pRT)
        return;

    R_ASSERT(Name && Name[0] && w && h);
    _order = CPU::QPC();

    dwWidth = w;
    dwHeight = h;
    fmt = f;
    sampleCount = SampleCount;

    SDL_GPUDevice* dev = HW.GetGpuDevice();
    if (!dev)
        return;

    RImplementation.Resources->Evict();

    SDL_GPUTextureFormat gpu_fmt = SdlGpuTextureUtils::ConvertTextureFormat(fmt);
    if (gpu_fmt == SDL_GPU_TEXTUREFORMAT_INVALID)
        gpu_fmt = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;

    const bool is_depth = SdlGpuTextureUtils::IsDepthFormat(gpu_fmt);
    SDL_GPUTextureUsageFlags usage = is_depth
                                         ? (SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER)
                                         : (SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER);

    if (!SDL_GPUTextureSupportsFormat(dev, gpu_fmt, SDL_GPU_TEXTURETYPE_2D, usage))
    {
        if (is_depth)
        {
            const SDL_GPUTextureFormat fallback_depth = HW.DepthStencilFormat();
            if (SDL_GPUTextureSupportsFormat(dev, fallback_depth, SDL_GPU_TEXTURETYPE_2D, usage))
                gpu_fmt = fallback_depth;
        }
        else if (gpu_fmt == SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT &&
                 SDL_GPUTextureSupportsFormat(dev, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT, SDL_GPU_TEXTURETYPE_2D,
                                              usage))
        {
            gpu_fmt = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
        }
    }

    SDL_GPUTextureCreateInfo ci{};
    ci.type = SDL_GPU_TEXTURETYPE_2D;
    ci.format = gpu_fmt;
    ci.usage = usage;
    ci.width = w;
    ci.height = h;
    ci.layer_count_or_depth = 1;
    ci.num_levels = 1;
    ci.sample_count = SDL_GPU_SAMPLECOUNT_1;

    pRT = SDL_CreateGPUTexture(dev, &ci);
    if (!pRT)
    {
        Msg("! [sdl][gpu][rt]: SDL_CreateGPUTexture failed for '%s' (%ux%u, fmt=%d): %s", Name, w, h, int(gpu_fmt),
            SDL_GetError());
        return;
    }

    SDL_SetGPUTextureName(dev, pRT, Name);
    gpu_format = gpu_fmt;
    pZRT = pRT;

    HW.RegisterTextureMeta(pRT, SdlGpuTextureMeta{gpu_fmt, SDL_GPU_TEXTURETYPE_2D, w, h, is_depth});

    pTexture = RImplementation.Resources->_CreateTexture(Name);
    pTexture->surface_set(pRT);
    pTexture->size_set(w, h);
}

void CRT::destroy()
{
    if (pTexture._get())
    {
        pTexture->surface_set(nullptr);
        pTexture = nullptr;
    }
    if (pRT)
    {
        HW.UnregisterTextureMeta(pRT);
        if (HW.GetGpuDevice())
            SDL_ReleaseGPUTexture(HW.GetGpuDevice(), pRT);
        pRT = nullptr;
    }
    pZRT = nullptr;
    gpu_format = SDL_GPU_TEXTUREFORMAT_INVALID;
}

void CRT::reset_begin()
{
    destroy();
}

void CRT::reset_end()
{
    create(cName.c_str(), dwWidth, dwHeight, fmt, sampleCount, n_slices, {dwFlags});
}

void CRT::resolve_into(CRT& destination) const
{
    if (pRT && destination.pRT)
        HW.Tape().RecordBlit(pRT, dwWidth, dwHeight, destination.pRT, destination.dwWidth, destination.dwHeight);
}

void resptrcode_crt::create(LPCSTR Name, u32 w, u32 h, D3DFORMAT f, u32 SampleCount /*= 1*/, u32 /*slices_num = 1*/,
                            Flags32 flags /*= {}*/)
{
    _set(RImplementation.Resources->_CreateRT(Name, w, h, f, SampleCount, 1, flags));
}
} // namespace xray::render::RENDER_NAMESPACE
