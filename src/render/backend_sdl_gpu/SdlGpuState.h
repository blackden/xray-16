#pragma once

#include "shared/SH_Texture.h"

#include <SDL3/SDL_gpu.h>

#include <cstdint>

namespace xray::render::RENDER_NAMESPACE
{
class CBackend;

struct SdlGpuDepthStencilDesc
{
    BOOL DepthEnable{TRUE};
    BOOL DepthWriteMask{TRUE};
    D3DCMPFUNC DepthFunc{D3DCMP_LESSEQUAL};
    BOOL StencilEnable{FALSE};
    u32 StencilMask{0xFFFFFFFFu};
    u32 StencilWriteMask{0xFFFFFFFFu};
    D3DSTENCILOP StencilFailOp{D3DSTENCILOP_KEEP};
    D3DSTENCILOP StencilDepthFailOp{D3DSTENCILOP_KEEP};
    D3DSTENCILOP StencilPassOp{D3DSTENCILOP_KEEP};
    D3DCMPFUNC StencilFunc{D3DCMP_ALWAYS};
    u32 StencilRef{0};
};

struct SdlGpuBlendDesc
{
    BOOL BlendEnable{FALSE};
    D3DBLEND SrcBlend{D3DBLEND_ONE};
    D3DBLEND DestBlend{D3DBLEND_ZERO};
    D3DBLENDOP BlendOp{D3DBLENDOP_ADD};
    D3DBLEND SrcBlendAlpha{D3DBLEND_ONE};
    D3DBLEND DestBlendAlpha{D3DBLEND_ZERO};
    D3DBLENDOP BlendOpAlpha{D3DBLENDOP_ADD};
    u32 ColorMask{0xFu};
};

struct SdlGpuSamplerKey
{
    u32 address_u{D3DTADDRESS_WRAP};
    u32 address_v{D3DTADDRESS_WRAP};
    u32 address_w{D3DTADDRESS_WRAP};
    u32 mag_filter{D3DTEXF_LINEAR};
    u32 min_filter{D3DTEXF_LINEAR};
    u32 mip_filter{D3DTEXF_LINEAR};
    u32 max_anisotropy{1};
    float lod_bias{0.f};
    u32 compare_enable{0};
    u32 compare_func{D3D_COMPARISON_LESS_EQUAL};

    bool operator==(const SdlGpuSamplerKey& o) const noexcept
    {
        return address_u == o.address_u && address_v == o.address_v && address_w == o.address_w &&
               mag_filter == o.mag_filter && min_filter == o.min_filter && mip_filter == o.mip_filter &&
               max_anisotropy == o.max_anisotropy && lod_bias == o.lod_bias && compare_enable == o.compare_enable &&
               compare_func == o.compare_func;
    }
};

class SdlGpuState
{
private:
    D3DCULL rasterizerCullMode{D3DCULL_CCW};
    SdlGpuDepthStencilDesc m_pDepthStencilState;
    SdlGpuBlendDesc m_pBlendState;
    float m_uiMipLODBias{0.f};
    SdlGpuSamplerKey m_samplerStates[CTexture::mtMaxCombinedShaderTextures]{};

public:
    SdlGpuState();

    static SdlGpuState* Create();

    void Apply();
    void Apply(CBackend& cmd_list);
    void Release();

    void UpdateRenderState(u32 name, u32 value);
    void UpdateSamplerState(u32 stage, u32 name, u32 value);
};

namespace SdlGpuStateUtils
{
SDL_GPUFillMode ConvertFillMode(u32 mode) noexcept;
SDL_GPUCullMode ConvertCullMode(u32 mode) noexcept;
SDL_GPUCompareOp ConvertCmpFunction(u32 func) noexcept;
SDL_GPUStencilOp ConvertStencilOp(u32 op) noexcept;
SDL_GPUBlendFactor ConvertBlendArg(u32 arg) noexcept;
SDL_GPUBlendOp ConvertBlendOp(u32 op) noexcept;
SDL_GPUSamplerAddressMode ConvertTextureAddressMode(u32 mode) noexcept;
SDL_GPUFilter ConvertTextureFilter(u32 filter) noexcept;
SDL_GPUSamplerMipmapMode ConvertMipmapMode(u32 mip_filter) noexcept;
} // namespace SdlGpuStateUtils
} // namespace xray::render::RENDER_NAMESPACE
