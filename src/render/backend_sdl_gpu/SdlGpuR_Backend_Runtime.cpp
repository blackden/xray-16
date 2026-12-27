#include "stdafx.h"
#pragma hdrstop

#include "SdlGpuR_Backend_Runtime.h"

#include <algorithm>
#include <array>
#include <cstring>

namespace xray::render::RENDER_NAMESPACE
{
namespace
{
u8 ConvertColorMask(u32 mask) noexcept
{
    u8 out = 0;
    if (mask & D3DCOLORWRITEENABLE_RED)
        out |= SDL_GPU_COLORCOMPONENT_R;
    if (mask & D3DCOLORWRITEENABLE_GREEN)
        out |= SDL_GPU_COLORCOMPONENT_G;
    if (mask & D3DCOLORWRITEENABLE_BLUE)
        out |= SDL_GPU_COLORCOMPONENT_B;
    if (mask & D3DCOLORWRITEENABLE_ALPHA)
        out |= SDL_GPU_COLORCOMPONENT_A;
    return out;
}

u32 DeclTypeByteSize(u8 t) noexcept
{
    switch (t)
    {
    case D3DDECLTYPE_FLOAT1:
    case D3DDECLTYPE_D3DCOLOR:
    case D3DDECLTYPE_UBYTE4:
    case D3DDECLTYPE_UBYTE4N:
    case D3DDECLTYPE_SHORT2:
    case D3DDECLTYPE_SHORT2N:
    case D3DDECLTYPE_USHORT2N:
    case D3DDECLTYPE_UDEC3:
    case D3DDECLTYPE_DEC3N:
    case D3DDECLTYPE_FLOAT16_2:
        return 4;
    case D3DDECLTYPE_FLOAT2:
    case D3DDECLTYPE_SHORT4:
    case D3DDECLTYPE_SHORT4N:
    case D3DDECLTYPE_USHORT4N:
    case D3DDECLTYPE_FLOAT16_4:
        return 8;
    case D3DDECLTYPE_FLOAT3:
        return 12;
    case D3DDECLTYPE_FLOAT4:
        return 16;
    default:
        return 4;
    }
}

uint64_t HashGpuAttrs(const xr_vector<SDL_GPUVertexAttribute>& attrs) noexcept
{
    uint64_t h = 14695981039346656037ULL;
    auto mix = [&](uint64_t v) noexcept
    {
        h ^= v;
        h *= 1099511628211ULL;
    };
    mix(attrs.size());
    for (const auto& attr : attrs)
    {
        mix(attr.location);
        mix(attr.buffer_slot);
        mix(static_cast<uint64_t>(attr.format));
        mix(attr.offset);
    }
    return h;
}

void InspectDeclAttrs(const SDeclaration* decl, uint64_t& out_hash, bool& out_has_short_floats) noexcept
{
    out_hash = 0;
    out_has_short_floats = false;
    if (!decl || decl->gpu_attrs.empty())
        return;

    uint64_t h = 14695981039346656037ULL;
    auto mix = [&](uint64_t v) noexcept
    {
        h ^= v;
        h *= 1099511628211ULL;
    };
    mix(decl->gpu_attrs.size());
    for (const auto& attr : decl->gpu_attrs)
    {
        if (attr.format == SDL_GPU_VERTEXELEMENTFORMAT_SHORT2 || attr.format == SDL_GPU_VERTEXELEMENTFORMAT_SHORT4)
            out_has_short_floats = true;
        mix(attr.location);
        mix(attr.buffer_slot);
        mix(static_cast<uint64_t>(attr.format));
        mix(attr.offset);
    }
    out_hash = h;
}

const SdlGpuWidenedVB* EnsureWidenedVB(SDL_GPUBuffer* orig_vb, const SDeclaration* decl, u32 orig_stride)
{
    if (!orig_vb || !decl)
        return nullptr;

    if (const auto* existing = HW.FindWidenedVB(orig_vb))
        return existing;

    const auto* src_bytes = HW.FindStaticVBData(orig_vb);
    if (!src_bytes || src_bytes->empty())
        return nullptr;

    const u32 stride_in = orig_stride ? orig_stride : decl->vertex_stride;
    if (stride_in == 0 || src_bytes->size() < stride_in)
        return nullptr;

    struct ElemMap
    {
        u32 old_off;
        u32 new_off;
        u32 old_size;
        u8 type;
    };

    xr_vector<ElemMap> elems;
    u32 new_stride = 0;
    for (const D3DVERTEXELEMENT9& ve : decl->dcl_code)
    {
        if (ve.Stream == 0xFF)
            break;
        if (ve.Stream != 0)
            continue;
        const u32 osz = DeclTypeByteSize(ve.Type);
        const u32 nsz = (ve.Type == D3DDECLTYPE_SHORT2) ? 8u : (ve.Type == D3DDECLTYPE_SHORT4) ? 16u : osz;
        elems.push_back(ElemMap{ve.Offset, new_stride, osz, ve.Type});
        new_stride += nsz;
    }

    if (new_stride == 0)
        return nullptr;

    const size_t vert_count = src_bytes->size() / stride_in;
    xr_vector<u8> dst_bytes(vert_count * new_stride, 0);
    const u8* src_ptr = src_bytes->data();
    u8* dst_ptr = dst_bytes.data();

    for (size_t v = 0; v < vert_count; ++v)
    {
        const u8* sv = src_ptr + v * stride_in;
        u8* dv = dst_ptr + v * new_stride;
        for (const auto& e : elems)
        {
            if (e.old_off + e.old_size > stride_in)
                continue;
            if (e.type == D3DDECLTYPE_SHORT2)
            {
                s16 s[2]{};
                std::memcpy(s, sv + e.old_off, 4);
                const float f[2]{static_cast<float>(s[0]), static_cast<float>(s[1])};
                std::memcpy(dv + e.new_off, f, 8);
            }
            else if (e.type == D3DDECLTYPE_SHORT4)
            {
                s16 s[4]{};
                std::memcpy(s, sv + e.old_off, 8);
                const float f[4]{static_cast<float>(s[0]), static_cast<float>(s[1]), static_cast<float>(s[2]),
                                 static_cast<float>(s[3])};
                std::memcpy(dv + e.new_off, f, 16);
            }
            else
            {
                std::memcpy(dv + e.new_off, sv + e.old_off, e.old_size);
            }
        }
    }

    SDL_GPUDevice* dev = HW.GetGpuDevice();
    if (!dev)
        return nullptr;

    SDL_GPUBufferCreateInfo bci{};
    bci.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
    bci.size = static_cast<u32>(dst_bytes.size());
    SDL_GPUBuffer* new_vb = SDL_CreateGPUBuffer(dev, &bci);
    if (!new_vb)
        return nullptr;

    SDL_SetGPUBufferName(dev, new_vb, "WidenedFloatVB");
    HW.Tape().QueueBufferUpload(new_vb, 0, dst_bytes.data(), static_cast<u32>(dst_bytes.size()), false);

    SdlGpuWidenedVB widened;
    widened.buffer = new_vb;
    widened.stride = new_stride;
    widened.attrs.assign(decl->gpu_attrs.begin(), decl->gpu_attrs.end());
    for (auto& attr : widened.attrs)
    {
        for (const auto& e : elems)
        {
            if (e.old_off == attr.offset)
            {
                attr.offset = e.new_off;
                break;
            }
        }
        if (attr.format == SDL_GPU_VERTEXELEMENTFORMAT_SHORT2)
            attr.format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
        else if (attr.format == SDL_GPU_VERTEXELEMENTFORMAT_SHORT4)
            attr.format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4;
    }

    HW.RegisterWidenedVB(orig_vb, std::move(widened));
    return HW.FindWidenedVB(orig_vb);
}

bool IsTextureTypeCompatible(shader_compiler::ReflectedTextureType expected, SDL_GPUTextureType actual) noexcept
{
    switch (expected)
    {
    case shader_compiler::ReflectedTextureType::TextureCube:
        return actual == SDL_GPU_TEXTURETYPE_CUBE || actual == SDL_GPU_TEXTURETYPE_CUBE_ARRAY;
    case shader_compiler::ReflectedTextureType::Texture3D:
        return actual == SDL_GPU_TEXTURETYPE_3D;
    case shader_compiler::ReflectedTextureType::Texture2D:
        return actual == SDL_GPU_TEXTURETYPE_2D || actual == SDL_GPU_TEXTURETYPE_2D_ARRAY;
    case shader_compiler::ReflectedTextureType::Texture2DArray:
        return actual == SDL_GPU_TEXTURETYPE_2D_ARRAY;
    case shader_compiler::ReflectedTextureType::TextureCubeArray:
        return actual == SDL_GPU_TEXTURETYPE_CUBE_ARRAY;
    default:
        return true;
    }
}

bool IsActiveAttachment(SDL_GPUTexture* tex, const SdlGpuPassTargetKey& targets) noexcept
{
    if (!tex)
        return false;
    if (tex == targets.depth)
        return true;
    for (SDL_GPUTexture* rt : targets.color)
    {
        if (tex == rt)
            return true;
    }
    return false;
}

SDL_GPUTexture* SanitizeSampledTexture(SDL_GPUTexture* tex, shader_compiler::ReflectedTextureType expected_type,
                                       const SdlGpuPassTargetKey& targets, const SdlGpuTextureMeta* meta,
                                       SDL_GPUTexture* generic_rt0, SDL_GPUTexture* generic_rt0_r,
                                       SDL_GPUTexture* generic_snapshot, SDL_GPUTexture* dummy_tex) noexcept
{
    if (!tex)
        return dummy_tex;

    if (meta && !IsTextureTypeCompatible(expected_type, meta->type))
        return dummy_tex;

    if (IsActiveAttachment(tex, targets))
    {
        if (generic_snapshot && generic_snapshot != targets.color[0] &&
            !IsActiveAttachment(generic_snapshot, targets) && (tex == generic_rt0 || tex == generic_rt0_r))
        {
            return generic_snapshot;
        }
        return dummy_tex;
    }

    return tex;
}

void ResolveTextureAndSampler(const SdlGpuDrawInputs& in, SdlGpuContextState& ctx, const SdlGpuPassTargetKey& targets,
                              bool is_vertex, const shader_compiler::ReflectedSampler& rs,
                              const SdlGpuCompiledStage* other_stage, SDL_GPUTexture* gen0, SDL_GPUTexture* gen0_r,
                              SDL_GPUTexture* gen_snap, u64 cur_sampler_gen, float cur_mip_bias,
                              SDL_GPUTexture*& out_tex, SDL_GPUSampler*& out_sampler)
{
    CTexture* tex = nullptr;
    u32 samp_stage = is_vertex ? (CTexture::rstVertex + rs.slot) : rs.slot;

    if (is_vertex)
    {
        if (rs.slot < CTexture::mtMaxVertexShaderTextures)
            tex = in.textures_vs[rs.slot];
    }
    else
    {
        if (rs.slot < CTexture::mtMaxPixelShaderTextures)
            tex = in.textures_ps[rs.slot];
    }

    // Cross-stage fallback (e.g. s_tonemap used in both VS and PS but bound once on one stage)
    if (!tex && other_stage)
    {
        for (const auto& other_rs : other_stage->metadata.samplers)
        {
            if (other_rs.name == rs.name)
            {
                if (is_vertex && other_rs.slot < CTexture::mtMaxPixelShaderTextures && in.textures_ps[other_rs.slot])
                {
                    tex = in.textures_ps[other_rs.slot];
                    samp_stage = other_rs.slot;
                }
                else if (!is_vertex && other_rs.slot < CTexture::mtMaxVertexShaderTextures &&
                         in.textures_vs[other_rs.slot])
                {
                    tex = in.textures_vs[other_rs.slot];
                    samp_stage = CTexture::rstVertex + other_rs.slot;
                }
                break;
            }
        }
    }

    if (tex)
        out_tex = tex->surface_get();

    if (samp_stage < CTexture::mtMaxCombinedShaderTextures)
    {
        SdlGpuSamplerKey& slot_key = ctx.samplers[samp_stage];
        const bool needs_shadow_override = (rs.is_shadow_compare && slot_key.compare_enable == 0);
        if (needs_shadow_override)
        {
            SdlGpuSamplerKey skey = slot_key;
            skey.lod_bias = cur_mip_bias;
            skey.compare_enable = 1;
            skey.compare_func = D3D_COMPARISON_LESS_EQUAL;
            out_sampler = HW.GetOrCreateSampler(skey);
        }
        else if (ctx.resolved_sampler_valid[samp_stage] && ctx.resolved_sampler_gen[samp_stage] == cur_sampler_gen &&
                 ctx.resolved_lod_bias[samp_stage] == cur_mip_bias && slot_key.lod_bias == cur_mip_bias)
        {
            out_sampler = ctx.resolved_samplers[samp_stage];
        }
        else
        {
            slot_key.lod_bias = cur_mip_bias;
            out_sampler = HW.GetOrCreateSampler(slot_key);
            ctx.resolved_samplers[samp_stage] = out_sampler;
            ctx.resolved_sampler_gen[samp_stage] = cur_sampler_gen;
            ctx.resolved_lod_bias[samp_stage] = cur_mip_bias;
            ctx.resolved_sampler_valid[samp_stage] = (out_sampler != nullptr);
        }
    }
    else
    {
        SdlGpuSamplerKey skey{};
        if (rs.is_shadow_compare)
        {
            skey.compare_enable = 1;
            skey.compare_func = D3D_COMPARISON_LESS_EQUAL;
        }
        out_sampler = HW.GetOrCreateSampler(skey);
    }

    const SdlGpuTextureMeta* meta = out_tex ? HW.FindTextureMeta(out_tex) : nullptr;
    out_tex = SanitizeSampledTexture(out_tex, rs.texture_type, targets, meta, gen0, gen0_r, gen_snap,
                                     HW.GetDummyTexture(rs.texture_type));
}
} // namespace

void SdlGpuExecuteDraw(const SdlGpuDrawInputs& in)
{
    if (!HW.GetGpuDevice() || !in.vs || in.prim_count == 0)
        return;

    const SdlGpuCompiledStage* vs_stage = HW.FindShaderMeta(in.vs);
    const SdlGpuCompiledStage* ps_stage = in.ps ? HW.FindShaderMeta(in.ps) : HW.NullFragmentStage();
    if (!vs_stage || !ps_stage)
        return;

    SdlGpuPassTargetKey targets{};
    u32 rt_w = 0;
    u32 rt_h = 0;
    u32 num_color_targets = 0;
    uint32_t color_formats[4]{};
    for (u32 i = 0; i < 4; ++i)
    {
        targets.color[i] = in.rt[i];
        if (in.rt[i])
        {
            num_color_targets = i + 1;
            const auto* meta = HW.FindTextureMeta(in.rt[i]);
            color_formats[i] = static_cast<uint32_t>(meta ? meta->format : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM);
            if (rt_w == 0 && meta)
            {
                rt_w = meta->width;
                rt_h = meta->height;
            }
        }
        else
        {
            color_formats[i] = static_cast<uint32_t>(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM);
        }
    }
    targets.depth = in.zb;
    const bool has_depth = (in.zb != nullptr);
    uint32_t depth_format = static_cast<uint32_t>(SDL_GPU_TEXTUREFORMAT_INVALID);
    if (has_depth)
    {
        const auto* meta = HW.FindTextureMeta(in.zb);
        depth_format = static_cast<uint32_t>(meta ? meta->format : HW.DepthStencilFormat());
        if (rt_w == 0 && meta)
        {
            rt_w = meta->width;
            rt_h = meta->height;
        }
    }
    if (rt_w == 0 || rt_h == 0)
    {
        const auto sz = CHW::GetSurfaceSize();
        rt_w = sz.first;
        rt_h = sz.second;
    }
    targets.target_w = rt_w;
    targets.target_h = rt_h;

    SdlGpuContextState& ctx = HW.MutableState(in.context_id);

    SDL_GPUBuffer* active_vb = in.vb;
    u32 active_stride = in.vb_stride;
    const SdlGpuWidenedVB* widened = nullptr;
    uint64_t decl_attrs_hash = 0;
    bool has_vertex_attrs = false;
    if (in.decl)
    {
        bool has_short_floats = false;
        InspectDeclAttrs(in.decl, decl_attrs_hash, has_short_floats);
        if (has_short_floats && active_vb)
            widened = EnsureWidenedVB(active_vb, in.decl, in.vb_stride);

        if (widened && widened->buffer)
        {
            active_vb = widened->buffer;
            active_stride = widened->stride;
            has_vertex_attrs = !widened->attrs.empty();
            decl_attrs_hash = has_vertex_attrs ? HashGpuAttrs(widened->attrs) : 0;
        }
        else if (!in.decl->gpu_attrs.empty())
        {
            if (active_stride == 0)
                active_stride = in.decl->vertex_stride;
            has_vertex_attrs = true;
        }
    }

    const auto prim_type = TranslateTopology(in.prim_type);
    const auto fill_mode = SdlGpuStateUtils::ConvertFillMode(in.fill_mode);
    const auto cull_mode = SdlGpuStateUtils::ConvertCullMode(in.cull_mode);
    const bool z_enable = (in.z_enable != 0);
    const bool z_write = (ctx.z_write != 0);
    const auto z_func = SdlGpuStateUtils::ConvertCmpFunction(in.z_func);
    const bool stencil_enable = (in.stencil_enable != 0 && in.stencil_enable != u32(-1));
    const u8 stencil_mask = static_cast<u8>(in.stencil_mask & 0xFFu);
    const u8 stencil_writemask = static_cast<u8>(in.stencil_writemask & 0xFFu);
    const auto stencil_fail = SdlGpuStateUtils::ConvertStencilOp(in.stencil_fail);
    const auto stencil_pass = SdlGpuStateUtils::ConvertStencilOp(in.stencil_pass);
    const auto stencil_zfail = SdlGpuStateUtils::ConvertStencilOp(in.stencil_zfail);
    const auto stencil_func = SdlGpuStateUtils::ConvertCmpFunction(in.stencil_func);
    const u8 write_mask =
        (in.colorwrite_mask == u32(-1)) ? static_cast<u8>(0xFu) : ConvertColorMask(in.colorwrite_mask);
    const bool blend_enable = (ctx.blend.BlendEnable != 0);
    const auto src_color = SdlGpuStateUtils::ConvertBlendArg(ctx.blend.SrcBlend);
    const auto dst_color = SdlGpuStateUtils::ConvertBlendArg(ctx.blend.DestBlend);
    const auto color_op = SdlGpuStateUtils::ConvertBlendOp(ctx.blend.BlendOp);
    const auto src_alpha = SdlGpuStateUtils::ConvertBlendArg(ctx.blend.SrcBlendAlpha);
    const auto dst_alpha = SdlGpuStateUtils::ConvertBlendArg(ctx.blend.DestBlendAlpha);
    const auto alpha_op = SdlGpuStateUtils::ConvertBlendOp(ctx.blend.BlendOpAlpha);

    const bool using_widened = (widened && widened->buffer);
    SdlGpuFastPsoKey fast_key;
    std::memset(&fast_key, 0, sizeof(fast_key));
    fast_key.vs_stage = vs_stage->gpu_shader;
    fast_key.ps_stage = ps_stage->gpu_shader;
    fast_key.decl_ptr = (!using_widened && has_vertex_attrs) ? static_cast<const void*>(in.decl) : nullptr;
    fast_key.widened_vb_ptr = using_widened ? static_cast<const void*>(widened->buffer) : nullptr;
    fast_key.decl_attrs_hash = decl_attrs_hash;
    fast_key.active_stride = (has_vertex_attrs && active_stride > 0) ? active_stride : 0u;
    for (u32 i = 0; i < num_color_targets; ++i)
        fast_key.color_formats[i] = color_formats[i];
    fast_key.depth_format = has_depth ? depth_format : static_cast<uint32_t>(SDL_GPU_TEXTUREFORMAT_INVALID);
    fast_key.num_color_targets = static_cast<uint8_t>(num_color_targets);
    fast_key.has_depth = has_depth ? 1u : 0u;
    fast_key.primitive_type = static_cast<uint8_t>(prim_type);
    fast_key.fill_mode = static_cast<uint8_t>(fill_mode);
    fast_key.cull_mode = static_cast<uint8_t>(cull_mode);
    fast_key.z_flags = static_cast<uint8_t>((z_enable ? 1u : 0u) | (z_write ? 2u : 0u) | (stencil_enable ? 4u : 0u));
    fast_key.z_func = static_cast<uint8_t>(z_func);
    fast_key.stencil_mask = stencil_mask;
    fast_key.stencil_writemask = stencil_writemask;
    fast_key.stencil_fail = static_cast<uint8_t>(stencil_fail);
    fast_key.stencil_pass = static_cast<uint8_t>(stencil_pass);
    fast_key.stencil_zfail = static_cast<uint8_t>(stencil_zfail);
    fast_key.stencil_func = static_cast<uint8_t>(stencil_func);
    if (num_color_targets > 0)
    {
        fast_key.color_write_mask = write_mask;
        fast_key.blend_enable = blend_enable ? 1u : 0u;
        fast_key.blend_color_op = static_cast<uint8_t>(color_op);
        fast_key.blend_src_color = static_cast<uint8_t>(src_color);
        fast_key.blend_dst_color = static_cast<uint8_t>(dst_color);
        fast_key.blend_alpha_op = static_cast<uint8_t>(alpha_op);
        fast_key.blend_src_alpha = static_cast<uint8_t>(src_alpha);
        fast_key.blend_dst_alpha = static_cast<uint8_t>(dst_alpha);
    }

    SDL_GPUGraphicsPipeline* pso = nullptr;
    if (!HW.PsoCache().FindFast(fast_key, pso))
    {
        SdlGpuPsoDesc pso_desc{};
        pso_desc.vertex_shader = vs_stage;
        pso_desc.fragment_shader = ps_stage;
        pso_desc.primitive_type = prim_type;
        pso_desc.rasterizer_state = MakeDefaultRasterizerState();
        pso_desc.multisample_state = MakeDefaultMultisampleState();
        pso_desc.depth_stencil_state = MakeDefaultDepthStencilState();
        pso_desc.depth_stencil_format = static_cast<SDL_GPUTextureFormat>(depth_format);
        pso_desc.has_depth_stencil_target = has_depth;

        if (widened && widened->buffer)
            pso_desc.vertex_attributes.assign(widened->attrs.begin(), widened->attrs.end());
        else if (in.decl && !in.decl->gpu_attrs.empty())
            pso_desc.vertex_attributes.assign(in.decl->gpu_attrs.begin(), in.decl->gpu_attrs.end());

        if (!pso_desc.vertex_attributes.empty() && active_stride > 0)
        {
            SDL_GPUVertexBufferDescription vbd{};
            vbd.slot = 0;
            vbd.pitch = active_stride;
            vbd.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
            vbd.instance_step_rate = 0;
            pso_desc.vertex_buffers.push_back(vbd);
        }

        pso_desc.rasterizer_state.fill_mode = fill_mode;
        pso_desc.rasterizer_state.cull_mode = cull_mode;
        pso_desc.rasterizer_state.front_face = SDL_GPU_FRONTFACE_CLOCKWISE;
        pso_desc.rasterizer_state.enable_depth_clip = true;

        pso_desc.depth_stencil_state.enable_depth_test = z_enable;
        pso_desc.depth_stencil_state.enable_depth_write = z_write;
        pso_desc.depth_stencil_state.compare_op = z_func;
        pso_desc.depth_stencil_state.enable_stencil_test = stencil_enable;
        pso_desc.depth_stencil_state.compare_mask = stencil_mask;
        pso_desc.depth_stencil_state.write_mask = stencil_writemask;

        SDL_GPUStencilOpState st_op{};
        st_op.fail_op = stencil_fail;
        st_op.pass_op = stencil_pass;
        st_op.depth_fail_op = stencil_zfail;
        st_op.compare_op = stencil_func;
        pso_desc.depth_stencil_state.front_stencil_state = st_op;
        pso_desc.depth_stencil_state.back_stencil_state = st_op;

        pso_desc.color_targets.reserve(num_color_targets);
        for (u32 i = 0; i < num_color_targets; ++i)
        {
            SDL_GPUColorTargetDescription ctd{};
            ctd.format = static_cast<SDL_GPUTextureFormat>(color_formats[i]);
            ctd.blend_state.enable_blend = blend_enable;
            ctd.blend_state.src_color_blendfactor = src_color;
            ctd.blend_state.dst_color_blendfactor = dst_color;
            ctd.blend_state.color_blend_op = color_op;
            ctd.blend_state.src_alpha_blendfactor = src_alpha;
            ctd.blend_state.dst_alpha_blendfactor = dst_alpha;
            ctd.blend_state.alpha_blend_op = alpha_op;
            ctd.blend_state.enable_color_write_mask = true;
            ctd.blend_state.color_write_mask = write_mask;
            pso_desc.color_targets.push_back(ctd);
        }

        std::string pso_err;
        pso = HW.PsoCache().GetOrCreate(pso_desc, &pso_err);
        HW.PsoCache().RememberFast(fast_key, pso);
    }
    if (!pso)
        return;

    SDL_GPUTexture* gen0 = (RImplementation.Target && RImplementation.Target->rt_Generic_0)
                               ? RImplementation.Target->rt_Generic_0->pRT
                               : nullptr;
    SDL_GPUTexture* gen0_r = (RImplementation.Target && RImplementation.Target->rt_Generic_0_r)
                                 ? RImplementation.Target->rt_Generic_0_r->pRT
                                 : nullptr;
    SDL_GPUTexture* gen_snap = (RImplementation.Target && RImplementation.Target->rt_Generic)
                                   ? RImplementation.Target->rt_Generic->pRT
                                   : nullptr;
    const u64 cur_sampler_gen = HW.SamplerGeneration();
    const float cur_mip_bias = ps_r__tf_Mipbias;

    constexpr u32 kMaxSamplers = static_cast<u32>(CTexture::mtMaxCombinedShaderTextures);
    std::array<SDL_GPUTextureSamplerBinding, CTexture::mtMaxCombinedShaderTextures> vs_bindings;
    u32 vs_count = 0;
    for (const auto& rs : vs_stage->metadata.samplers)
    {
        if (rs.slot < kMaxSamplers)
            vs_count = std::max(vs_count, rs.slot + 1);
    }
    if (vs_count > 0)
        std::fill_n(vs_bindings.data(), vs_count, SDL_GPUTextureSamplerBinding{});
    for (const auto& rs : vs_stage->metadata.samplers)
    {
        if (rs.slot >= kMaxSamplers)
            continue;
        SDL_GPUTexture* tex = nullptr;
        SDL_GPUSampler* smp = nullptr;
        ResolveTextureAndSampler(in, ctx, targets, true, rs, ps_stage, gen0, gen0_r, gen_snap, cur_sampler_gen,
                                 cur_mip_bias, tex, smp);
        vs_bindings[rs.slot] = SDL_GPUTextureSamplerBinding{tex, smp};
    }

    std::array<SDL_GPUTextureSamplerBinding, CTexture::mtMaxCombinedShaderTextures> ps_bindings;
    u32 ps_count = 0;
    for (const auto& rs : ps_stage->metadata.samplers)
    {
        if (rs.slot < kMaxSamplers)
            ps_count = std::max(ps_count, rs.slot + 1);
    }
    if (ps_count > 0)
        std::fill_n(ps_bindings.data(), ps_count, SDL_GPUTextureSamplerBinding{});
    for (const auto& rs : ps_stage->metadata.samplers)
    {
        if (rs.slot >= kMaxSamplers)
            continue;
        SDL_GPUTexture* tex = nullptr;
        SDL_GPUSampler* smp = nullptr;
        ResolveTextureAndSampler(in, ctx, targets, false, rs, vs_stage, gen0, gen0_r, gen_snap, cur_sampler_gen,
                                 cur_mip_bias, tex, smp);
        ps_bindings[rs.slot] = SDL_GPUTextureSamplerBinding{tex, smp};
    }

    SdlGpuDrawRecord draw{};
    draw.pipeline = pso;
    if (ctx.has_viewport && ctx.viewport.w > 0.f && ctx.viewport.h > 0.f)
    {
        draw.viewport = ctx.viewport;
    }
    else
    {
        draw.viewport = SDL_GPUViewport{0.f, 0.f, static_cast<float>(rt_w), static_cast<float>(rt_h), 0.f, 1.f};
    }
    draw.has_scissor = ctx.has_scissor;
    draw.scissor = ctx.scissor;
    if (!ClampDrawRectsToTarget(draw, rt_w, rt_h))
        return;
    draw.has_stencil_ref = (in.stencil_enable != 0);
    draw.stencil_ref = static_cast<u8>(in.stencil_ref & 0xFFu);
    draw.vb = active_vb;
    draw.vb_offset = 0;
    draw.ib = in.ib;
    draw.indexed = in.indexed;
    if (in.indexed)
    {
        draw.index_count = GetIndexCount(in.prim_type, in.prim_count);
        draw.first_index = in.start_i;
        draw.vertex_offset = static_cast<s32>(in.base_v);
    }
    else
    {
        draw.vertex_count = in.count_v;
        draw.first_vertex = in.start_v;
    }

    const u32 vs_ubo_size = vs_stage->metadata.has_uniform_buffer
                                ? std::min<u32>(vs_stage->metadata.uniform_buffer.byte_size, R_constants::MAX_UBO_BYTES)
                                : 0u;
    const u32 ps_ubo_size = ps_stage->metadata.has_uniform_buffer
                                ? std::min<u32>(ps_stage->metadata.uniform_buffer.byte_size, R_constants::MAX_UBO_BYTES)
                                : 0u;

    ShaderCensusRecordDraw(in.vs, in.ps, in.prim_count);

    HW.Tape().RecordDraw(targets, draw, in.constants ? in.constants->vs_data() : nullptr, vs_ubo_size,
                         in.constants ? in.constants->vs_dirty() : false,
                         in.constants ? in.constants->ps_data() : nullptr, ps_ubo_size,
                         in.constants ? in.constants->ps_dirty() : false, vs_count ? vs_bindings.data() : nullptr,
                         vs_count, ps_count ? ps_bindings.data() : nullptr, ps_count);

    if (in.constants)
    {
        in.constants->clear_vs_dirty();
        in.constants->clear_ps_dirty();
    }
}

bool VerifyTextureSlotHygieneAndFeedbackGuard()
{
    std::unique_ptr<str_container> owned_str_container;
    if (!g_pStringContainer)
    {
        owned_str_container = std::make_unique<str_container>();
        g_pStringContainer = owned_str_container.get();
    }
    struct ScopedStrReset
    {
        bool active{};
        ~ScopedStrReset()
        {
            if (active)
                g_pStringContainer = nullptr;
        }
    } str_reset{owned_str_container != nullptr};

    auto* tex0 = reinterpret_cast<SDL_GPUTexture*>(std::uintptr_t{0x1001});
    auto* tex_snap = reinterpret_cast<SDL_GPUTexture*>(std::uintptr_t{0x1002});
    auto* tex_dummy = reinterpret_cast<SDL_GPUTexture*>(std::uintptr_t{0x1003});
    auto* tex_depth = reinterpret_cast<SDL_GPUTexture*>(std::uintptr_t{0x1004});

    SdlGpuPassTargetKey targets{};
    targets.color[0] = tex0;
    targets.depth = tex_depth;

    const SdlGpuTextureMeta meta_2d{SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTURETYPE_2D, 64, 64, false};
    const SdlGpuTextureMeta meta_cube{SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTURETYPE_CUBE, 64, 64, false};

    // 1. Type mismatch: cubemap bound to a 2D sampler slot must fall back to dummy_2d.
    if (SanitizeSampledTexture(tex_snap, shader_compiler::ReflectedTextureType::Texture2D, targets, &meta_cube, nullptr,
                               nullptr, nullptr, tex_dummy) != tex_dummy)
        return false;

    // 2. Compatible 2D non-attachment texture passes through unchanged.
    if (SanitizeSampledTexture(tex_snap, shader_compiler::ReflectedTextureType::Texture2D, targets, &meta_2d, nullptr,
                               nullptr, nullptr, tex_dummy) != tex_snap)
        return false;

    // 3. Feedback hazard on rt_Generic_0 redirects cleanly to rt_Generic snapshot.
    if (SanitizeSampledTexture(tex0, shader_compiler::ReflectedTextureType::Texture2D, targets, &meta_2d, tex0, tex0,
                               tex_snap, tex_dummy) != tex_snap)
        return false;

    // 4. Feedback hazard without snapshot (or on depth attachment) falls back to dummy.
    if (SanitizeSampledTexture(tex0, shader_compiler::ReflectedTextureType::Texture2D, targets, &meta_2d, nullptr,
                               nullptr, nullptr, tex_dummy) != tex_dummy)
        return false;
    if (SanitizeSampledTexture(tex_depth, shader_compiler::ReflectedTextureType::Texture2D, targets, &meta_2d, tex0,
                               tex0, tex_snap, tex_dummy) != tex_dummy)
        return false;

    // 5. CBackend::set_Textures clears interior unbound slot gaps (slots 0 and 2 bound -> slot 1 becomes nullptr).
    // Placement-construct into stack storage with elevated refcounts so ~CTexture() never touches null Resources.
    auto backend = std::make_unique<CBackend>();
    backend->Invalidate();
    alignas(CTexture) unsigned char buf0[sizeof(CTexture)]{};
    alignas(CTexture) unsigned char buf1[sizeof(CTexture)]{};
    alignas(CTexture) unsigned char buf2[sizeof(CTexture)]{};
    auto* t0 = new (buf0) CTexture();
    auto* t1 = new (buf1) CTexture();
    auto* t2 = new (buf2) CTexture();
    t0->ref_count.store(10, std::memory_order_relaxed);
    t1->ref_count.store(10, std::memory_order_relaxed);
    t2->ref_count.store(10, std::memory_order_relaxed);
    t0->surface_set(tex0);
    t1->surface_set(tex_snap);
    t2->surface_set(tex_depth);
    t0->PostLoad();
    t1->PostLoad();
    t2->PostLoad();

    STextureList full_list;
    full_list.emplace_back(0u, ref_texture(t0));
    full_list.emplace_back(1u, ref_texture(t1));
    full_list.emplace_back(2u, ref_texture(t2));
    backend->set_Textures(&full_list);
    const bool full_bound = (backend->get_ActiveTexture(0) == t0) && (backend->get_ActiveTexture(1) == t1) &&
                            (backend->get_ActiveTexture(2) == t2);

    STextureList sparse_list;
    sparse_list.emplace_back(0u, ref_texture(t0));
    sparse_list.emplace_back(2u, ref_texture(t2));
    backend->set_Textures(&sparse_list);
    const bool gap_cleared = (backend->get_ActiveTexture(0) == t0) && (backend->get_ActiveTexture(1) == nullptr) &&
                             (backend->get_ActiveTexture(2) == t2);
    sparse_list.clear();
    full_list.clear();
    backend->Invalidate();
    return full_bound && gap_cleared;
}
} // namespace xray::render::RENDER_NAMESPACE
