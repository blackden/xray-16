#include "stdafx.h"
#include "SdlGpuState.h"

namespace xray::render::RENDER_NAMESPACE
{
namespace SdlGpuStateUtils
{
SDL_GPUFillMode ConvertFillMode(u32 mode) noexcept
{
    switch (mode)
    {
    case D3DFILL_POINT:
    case D3DFILL_WIREFRAME:
        return SDL_GPU_FILLMODE_LINE;
    case D3DFILL_SOLID:
    default:
        return SDL_GPU_FILLMODE_FILL;
    }
}

SDL_GPUCullMode ConvertCullMode(u32 mode) noexcept
{
    // OpenGL maps D3DCULL_CW -> GL_BACK and D3DCULL_CCW -> GL_FRONT with GL_CCW.
    // With front_face = SDL_GPU_FRONTFACE_CLOCKWISE (matching Vulkan/Metal Y-down NDC),
    // BACK/FRONT match OpenGL 1:1.
    switch (mode)
    {
    case D3DCULL_CW:
        return SDL_GPU_CULLMODE_BACK;
    case D3DCULL_CCW:
        return SDL_GPU_CULLMODE_FRONT;
    case D3DCULL_NONE:
    default:
        return SDL_GPU_CULLMODE_NONE;
    }
}

SDL_GPUCompareOp ConvertCmpFunction(u32 func) noexcept
{
    switch (func)
    {
    case D3DCMP_NEVER:
        return SDL_GPU_COMPAREOP_NEVER;
    case D3DCMP_LESS:
        return SDL_GPU_COMPAREOP_LESS;
    case D3DCMP_EQUAL:
        return SDL_GPU_COMPAREOP_EQUAL;
    case D3DCMP_LESSEQUAL:
        return SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
    case D3DCMP_GREATER:
        return SDL_GPU_COMPAREOP_GREATER;
    case D3DCMP_NOTEQUAL:
        return SDL_GPU_COMPAREOP_NOT_EQUAL;
    case D3DCMP_GREATEREQUAL:
        return SDL_GPU_COMPAREOP_GREATER_OR_EQUAL;
    case D3DCMP_ALWAYS:
        return SDL_GPU_COMPAREOP_ALWAYS;
    case 0xFFFFFFFFu: // Uninitialized sentinel after CBackend::Invalidate()
        return SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
    default:
        return SDL_GPU_COMPAREOP_ALWAYS;
    }
}

SDL_GPUStencilOp ConvertStencilOp(u32 op) noexcept
{
    switch (op)
    {
    case D3DSTENCILOP_KEEP:
        return SDL_GPU_STENCILOP_KEEP;
    case D3DSTENCILOP_ZERO:
        return SDL_GPU_STENCILOP_ZERO;
    case D3DSTENCILOP_REPLACE:
        return SDL_GPU_STENCILOP_REPLACE;
    case D3DSTENCILOP_INCRSAT:
        return SDL_GPU_STENCILOP_INCREMENT_AND_CLAMP;
    case D3DSTENCILOP_DECRSAT:
        return SDL_GPU_STENCILOP_DECREMENT_AND_CLAMP;
    case D3DSTENCILOP_INVERT:
        return SDL_GPU_STENCILOP_INVERT;
    case D3DSTENCILOP_INCR:
        return SDL_GPU_STENCILOP_INCREMENT_AND_WRAP;
    case D3DSTENCILOP_DECR:
        return SDL_GPU_STENCILOP_DECREMENT_AND_WRAP;
    default:
        return SDL_GPU_STENCILOP_KEEP;
    }
}

SDL_GPUBlendFactor ConvertBlendArg(u32 arg) noexcept
{
    switch (arg)
    {
    case D3DBLEND_ZERO:
        return SDL_GPU_BLENDFACTOR_ZERO;
    case D3DBLEND_ONE:
        return SDL_GPU_BLENDFACTOR_ONE;
    case D3DBLEND_SRCCOLOR:
        return SDL_GPU_BLENDFACTOR_SRC_COLOR;
    case D3DBLEND_INVSRCCOLOR:
        return SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_COLOR;
    case D3DBLEND_SRCALPHA:
        return SDL_GPU_BLENDFACTOR_SRC_ALPHA;
    case D3DBLEND_INVSRCALPHA:
        return SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    case D3DBLEND_DESTALPHA:
        return SDL_GPU_BLENDFACTOR_DST_ALPHA;
    case D3DBLEND_INVDESTALPHA:
        return SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_ALPHA;
    case D3DBLEND_DESTCOLOR:
        return SDL_GPU_BLENDFACTOR_DST_COLOR;
    case D3DBLEND_INVDESTCOLOR:
        return SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_COLOR;
    case D3DBLEND_SRCALPHASAT:
        return SDL_GPU_BLENDFACTOR_SRC_ALPHA_SATURATE;
    default:
        return SDL_GPU_BLENDFACTOR_ONE;
    }
}

SDL_GPUBlendOp ConvertBlendOp(u32 op) noexcept
{
    switch (op)
    {
    case D3DBLENDOP_ADD:
        return SDL_GPU_BLENDOP_ADD;
    case D3DBLENDOP_SUBTRACT:
        return SDL_GPU_BLENDOP_SUBTRACT;
    case D3DBLENDOP_REVSUBTRACT:
        return SDL_GPU_BLENDOP_REVERSE_SUBTRACT;
    case D3DBLENDOP_MIN:
        return SDL_GPU_BLENDOP_MIN;
    case D3DBLENDOP_MAX:
        return SDL_GPU_BLENDOP_MAX;
    default:
        return SDL_GPU_BLENDOP_ADD;
    }
}

SDL_GPUSamplerAddressMode ConvertTextureAddressMode(u32 mode) noexcept
{
    switch (mode)
    {
    case D3DTADDRESS_WRAP:
        return SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
    case D3DTADDRESS_MIRROR:
        return SDL_GPU_SAMPLERADDRESSMODE_MIRRORED_REPEAT;
    case D3DTADDRESS_CLAMP:
    case D3DTADDRESS_BORDER:
    default:
        return SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    }
}

SDL_GPUFilter ConvertTextureFilter(u32 filter) noexcept
{
    switch (filter)
    {
    case D3DTEXF_NONE:
    case D3DTEXF_POINT:
        return SDL_GPU_FILTER_NEAREST;
    case D3DTEXF_LINEAR:
    case D3DTEXF_ANISOTROPIC:
    default:
        return SDL_GPU_FILTER_LINEAR;
    }
}

SDL_GPUSamplerMipmapMode ConvertMipmapMode(u32 mip_filter) noexcept
{
    switch (mip_filter)
    {
    case D3DTEXF_NONE:
    case D3DTEXF_POINT:
        return SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    case D3DTEXF_LINEAR:
    case D3DTEXF_ANISOTROPIC:
    default:
        return SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
    }
}
} // namespace SdlGpuStateUtils

SdlGpuState::SdlGpuState() = default;

SdlGpuState* SdlGpuState::Create()
{
    return xr_new<SdlGpuState>();
}

void SdlGpuState::Apply()
{
    Apply(RCache);
}

void SdlGpuState::Apply(CBackend& cmd_list)
{
    cmd_list.set_CullMode(rasterizerCullMode);
    cmd_list.set_Z(m_pDepthStencilState.DepthEnable);
    cmd_list.set_ZFunc(m_pDepthStencilState.DepthFunc);
    cmd_list.set_Stencil(m_pDepthStencilState.StencilEnable, m_pDepthStencilState.StencilFunc,
                         m_pDepthStencilState.StencilRef, m_pDepthStencilState.StencilMask,
                         m_pDepthStencilState.StencilWriteMask, m_pDepthStencilState.StencilFailOp,
                         m_pDepthStencilState.StencilPassOp, m_pDepthStencilState.StencilDepthFailOp);
    cmd_list.set_ColorWriteEnable(m_pBlendState.ColorMask);

    auto& ctx_state = HW.MutableState(cmd_list.context_id);
    ctx_state.z_write = m_pDepthStencilState.DepthWriteMask;
    ctx_state.blend = m_pBlendState;
    const float mip_bias = ps_r__tf_Mipbias;
    for (u32 stage = 0; stage < CTexture::mtMaxCombinedShaderTextures; ++stage)
    {
        SdlGpuSamplerKey key = m_samplerStates[stage];
        key.lod_bias = mip_bias;
        if (!(ctx_state.samplers[stage] == key))
        {
            ctx_state.samplers[stage] = key;
            ctx_state.resolved_sampler_valid[stage] = false;
        }
    }
}

void SdlGpuState::Release()
{
    SdlGpuState* pState = this;
    xr_delete(pState);
}

void SdlGpuState::UpdateRenderState(u32 name, u32 value)
{
    switch (name)
    {
    case D3DRS_CULLMODE:
        rasterizerCullMode = static_cast<D3DCULL>(value);
        break;
    case D3DRS_ZENABLE:
        m_pDepthStencilState.DepthEnable = value ? TRUE : FALSE;
        break;
    case D3DRS_ZWRITEENABLE:
        m_pDepthStencilState.DepthWriteMask = value ? TRUE : FALSE;
        break;
    case D3DRS_ZFUNC:
        m_pDepthStencilState.DepthFunc = static_cast<D3DCMPFUNC>(value);
        break;
    case D3DRS_STENCILENABLE:
        m_pDepthStencilState.StencilEnable = value ? TRUE : FALSE;
        break;
    case D3DRS_STENCILMASK:
        m_pDepthStencilState.StencilMask = value;
        break;
    case D3DRS_STENCILWRITEMASK:
        m_pDepthStencilState.StencilWriteMask = value;
        break;
    case D3DRS_STENCILFAIL:
        m_pDepthStencilState.StencilFailOp = static_cast<D3DSTENCILOP>(value);
        break;
    case D3DRS_STENCILZFAIL:
        m_pDepthStencilState.StencilDepthFailOp = static_cast<D3DSTENCILOP>(value);
        break;
    case D3DRS_STENCILPASS:
        m_pDepthStencilState.StencilPassOp = static_cast<D3DSTENCILOP>(value);
        break;
    case D3DSTENCILOP_KEEP: // fallthrough impossible; handled above
    case D3DRS_STENCILFUNC:
        m_pDepthStencilState.StencilFunc = static_cast<D3DCMPFUNC>(value);
        break;
    case D3DRS_STENCILREF:
        m_pDepthStencilState.StencilRef = value;
        break;
    case D3DRS_SRCBLEND:
        m_pBlendState.SrcBlend = static_cast<D3DBLEND>(value);
        break;
    case D3DRS_DESTBLEND:
        m_pBlendState.DestBlend = static_cast<D3DBLEND>(value);
        break;
    case D3DRS_BLENDOP:
        m_pBlendState.BlendOp = static_cast<D3DBLENDOP>(value);
        break;
    case D3DRS_SRCBLENDALPHA:
        m_pBlendState.SrcBlendAlpha = static_cast<D3DBLEND>(value);
        break;
    case D3DRS_DESTBLENDALPHA:
        m_pBlendState.DestBlendAlpha = static_cast<D3DBLEND>(value);
        break;
    case D3DRS_BLENDOPALPHA:
        m_pBlendState.BlendOpAlpha = static_cast<D3DBLENDOP>(value);
        break;
    case D3DRS_ALPHABLENDENABLE:
        m_pBlendState.BlendEnable = value ? TRUE : FALSE;
        break;
    case D3DRS_COLORWRITEENABLE:
    case D3DRS_COLORWRITEENABLE1:
    case D3DRS_COLORWRITEENABLE2:
    case D3DRS_COLORWRITEENABLE3:
        m_pBlendState.ColorMask = value;
        break;
    case D3DRS_LIGHTING:
    case D3DRS_FOGENABLE:
    case D3DRS_ALPHATESTENABLE:
    case D3DRS_ALPHAREF:
    case XRDX11RS_ALPHATOCOVERAGE:
        break;
    default:
        break;
    }
}

void SdlGpuState::UpdateSamplerState(u32 stage, u32 name, u32 value)
{
    if (stage >= CTexture::mtMaxCombinedShaderTextures)
        return;

    SdlGpuSamplerKey& s = m_samplerStates[stage];
    switch (name)
    {
    case D3DSAMP_ADDRESSU:
        s.address_u = value;
        break;
    case D3DSAMP_ADDRESSV:
        s.address_v = value;
        break;
    case D3DSAMP_ADDRESSW:
        s.address_w = value;
        break;
    case D3DSAMP_MAGFILTER:
        s.mag_filter = value;
        break;
    case D3DSAMP_MINFILTER:
        s.min_filter = value;
        break;
    case D3DSAMP_MIPFILTER:
        s.mip_filter = value;
        break;
    case D3DSAMP_MIPMAPLODBIAS:
        s.lod_bias = static_cast<float>(value);
        break;
    case D3DSAMP_MAXANISOTROPY:
        s.max_anisotropy = value;
        break;
    case XRDX11SAMP_COMPARISONFILTER:
        s.compare_enable = value;
        break;
    case XRDX11SAMP_COMPARISONFUNC:
        s.compare_func = value;
        break;
    case D3DSAMP_BORDERCOLOR:
    case D3DSAMP_MAXMIPLEVEL:
        break;
    default:
        break;
    }
}
} // namespace xray::render::RENDER_NAMESPACE
