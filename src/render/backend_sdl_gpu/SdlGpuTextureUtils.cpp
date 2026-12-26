#include "stdafx.h"
#pragma hdrstop

#include "SdlGpuTextureUtils.hpp"

namespace xray::render::RENDER_NAMESPACE::SdlGpuTextureUtils
{
SDL_GPUTextureFormat ConvertTextureFormat(D3DFORMAT dx9FMT)
{
    switch (dx9FMT)
    {
    case D3DFMT_A8R8G8B8:
    case D3DFMT_A8B8G8R8:
    case D3DFMT_R5G6B5:
    case D3DFMT_Q8W8V8U8:
        return SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    case D3DFMT_L8:
        return SDL_GPU_TEXTUREFORMAT_R8_UNORM;
    case D3DFMT_V8U8:
        return SDL_GPU_TEXTUREFORMAT_R8G8_UNORM;
    case D3DFMT_G16R16:
    case D3DFMT_V16U16:
        return SDL_GPU_TEXTUREFORMAT_R16G16_UNORM;
    case D3DFMT_A16B16G16R16:
        return SDL_GPU_TEXTUREFORMAT_R16G16B16A16_UNORM;
    case D3DFMT_R16F:
        return SDL_GPU_TEXTUREFORMAT_R16_FLOAT;
    case D3DFMT_G16R16F:
        return SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT;
    case D3DFMT_A16B16G16R16F:
        return SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
    case D3DFMT_R32F:
        return SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
    case D3DFMT_A32B32G32R32F:
        return SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT;
    case D3DFMT_D24S8:
    case D3DFMT_D24X8:
        return HW.DepthStencilFormat();
    case D3DFMT_D16:
        return SDL_GPU_TEXTUREFORMAT_D16_UNORM;
    default:
        return SDL_GPU_TEXTUREFORMAT_INVALID;
    }
}

bool IsDepthFormat(SDL_GPUTextureFormat fmt) noexcept
{
    switch (fmt)
    {
    case SDL_GPU_TEXTUREFORMAT_D16_UNORM:
    case SDL_GPU_TEXTUREFORMAT_D24_UNORM:
    case SDL_GPU_TEXTUREFORMAT_D32_FLOAT:
    case SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT:
    case SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT:
        return true;
    default:
        return false;
    }
}
} // namespace xray::render::RENDER_NAMESPACE::SdlGpuTextureUtils
