#include "stdafx.h"
#pragma hdrstop

#include "SdlGpuR_Backend_Runtime.h"

#include <algorithm>
#include <array>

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

bool DeclHasShortFloats(const SDeclaration* decl) noexcept
{
    if (!decl)
        return false;
    for (const auto& attr : decl->gpu_attrs)
    {
        if (attr.format == SDL_GPU_VERTEXELEMENTFORMAT_SHORT2 || attr.format == SDL_GPU_VERTEXELEMENTFORMAT_SHORT4)
        {
            return true;
        }
    }
    return false;
}

const SdlGpuWidenedVB* EnsureWidenedVB(SDL_GPUBuffer* orig_vb, const SDeclaration* decl, u32 orig_stride)
{
    if (!orig_vb || !DeclHasShortFloats(decl))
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

void ResolveTextureAndSampler(const SdlGpuDrawInputs& in, const SdlGpuContextState& ctx,
                              const SdlGpuPassTargetKey& targets, bool is_vertex,
                              const shader_compiler::ReflectedSampler& rs, const SdlGpuCompiledStage* other_stage,
                              SDL_GPUTexture*& out_tex, SdlGpuSamplerKey& out_key)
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

    out_key = (samp_stage < CTexture::mtMaxCombinedShaderTextures) ? ctx.samplers[samp_stage] : SdlGpuSamplerKey{};

    if (tex)
        out_tex = tex->surface_get();

    if (rs.is_shadow_compare && out_key.compare_enable == 0)
    {
        out_key.compare_enable = 1;
        out_key.compare_func = D3D_COMPARISON_LESS_EQUAL;
    }

    SDL_GPUTexture* gen0 = (RImplementation.Target && RImplementation.Target->rt_Generic_0)
                               ? RImplementation.Target->rt_Generic_0->pRT
                               : nullptr;
    SDL_GPUTexture* gen0_r = (RImplementation.Target && RImplementation.Target->rt_Generic_0_r)
                                 ? RImplementation.Target->rt_Generic_0_r->pRT
                                 : nullptr;
    SDL_GPUTexture* gen_snap = (RImplementation.Target && RImplementation.Target->rt_Generic)
                                   ? RImplementation.Target->rt_Generic->pRT
                                   : nullptr;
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
    for (u32 i = 0; i < 4; ++i)
    {
        targets.color[i] = in.rt[i];
        if (in.rt[i])
        {
            num_color_targets = i + 1;
            if (rt_w == 0)
            {
                if (const auto* meta = HW.FindTextureMeta(in.rt[i]))
                {
                    rt_w = meta->width;
                    rt_h = meta->height;
                }
            }
        }
    }
    targets.depth = in.zb;
    if (rt_w == 0 && in.zb)
    {
        if (const auto* meta = HW.FindTextureMeta(in.zb))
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

    const SdlGpuContextState& ctx = HW.ActiveState(in.context_id);

    thread_local SdlGpuPsoDesc pso_desc{};
    pso_desc.vertex_buffers.clear();
    pso_desc.vertex_attributes.clear();
    pso_desc.color_targets.clear();
    pso_desc.debug_label.clear();
    pso_desc.vertex_shader = vs_stage;
    pso_desc.fragment_shader = ps_stage;
    pso_desc.primitive_type = TranslateTopology(in.prim_type);
    pso_desc.rasterizer_state = MakeDefaultRasterizerState();
    pso_desc.multisample_state = MakeDefaultMultisampleState();
    pso_desc.depth_stencil_state = MakeDefaultDepthStencilState();
    pso_desc.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    pso_desc.has_depth_stencil_target = false;

    SDL_GPUBuffer* active_vb = in.vb;
    u32 active_stride = in.vb_stride;
    if (in.decl)
    {
        const auto* widened = active_vb ? EnsureWidenedVB(active_vb, in.decl, in.vb_stride) : nullptr;
        if (widened && widened->buffer)
        {
            active_vb = widened->buffer;
            active_stride = widened->stride;
            pso_desc.vertex_attributes.assign(widened->attrs.begin(), widened->attrs.end());
        }
        else if (!in.decl->gpu_attrs.empty())
        {
            if (active_stride == 0)
                active_stride = in.decl->vertex_stride;
            pso_desc.vertex_attributes.assign(in.decl->gpu_attrs.begin(), in.decl->gpu_attrs.end());
        }
    }

    if (!pso_desc.vertex_attributes.empty() && active_stride > 0)
    {
        SDL_GPUVertexBufferDescription vbd{};
        vbd.slot = 0;
        vbd.pitch = active_stride;
        vbd.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
        vbd.instance_step_rate = 0;
        pso_desc.vertex_buffers.push_back(vbd);
    }

    pso_desc.rasterizer_state.fill_mode = SdlGpuStateUtils::ConvertFillMode(in.fill_mode);
    pso_desc.rasterizer_state.cull_mode = SdlGpuStateUtils::ConvertCullMode(in.cull_mode);
    pso_desc.rasterizer_state.front_face = SDL_GPU_FRONTFACE_CLOCKWISE;
    pso_desc.rasterizer_state.enable_depth_clip = true;

    pso_desc.multisample_state = MakeDefaultMultisampleState();

    pso_desc.depth_stencil_state.enable_depth_test = (in.z_enable != 0);
    pso_desc.depth_stencil_state.enable_depth_write = (ctx.z_write != 0);
    pso_desc.depth_stencil_state.compare_op = SdlGpuStateUtils::ConvertCmpFunction(in.z_func);
    pso_desc.depth_stencil_state.enable_stencil_test = (in.stencil_enable != 0 && in.stencil_enable != u32(-1));
    pso_desc.depth_stencil_state.compare_mask = static_cast<u8>(in.stencil_mask & 0xFFu);
    pso_desc.depth_stencil_state.write_mask = static_cast<u8>(in.stencil_writemask & 0xFFu);

    SDL_GPUStencilOpState st_op{};
    st_op.fail_op = SdlGpuStateUtils::ConvertStencilOp(in.stencil_fail);
    st_op.pass_op = SdlGpuStateUtils::ConvertStencilOp(in.stencil_pass);
    st_op.depth_fail_op = SdlGpuStateUtils::ConvertStencilOp(in.stencil_zfail);
    st_op.compare_op = SdlGpuStateUtils::ConvertCmpFunction(in.stencil_func);
    pso_desc.depth_stencil_state.front_stencil_state = st_op;
    pso_desc.depth_stencil_state.back_stencil_state = st_op;

    const u8 write_mask =
        (in.colorwrite_mask == u32(-1)) ? static_cast<u8>(0xFu) : ConvertColorMask(in.colorwrite_mask);
    pso_desc.color_targets.reserve(num_color_targets);
    for (u32 i = 0; i < num_color_targets; ++i)
    {
        SDL_GPUTextureFormat fmt = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        if (in.rt[i])
        {
            if (const auto* meta = HW.FindTextureMeta(in.rt[i]))
                fmt = meta->format;
        }
        SDL_GPUColorTargetDescription ctd{};
        ctd.format = fmt;
        ctd.blend_state.enable_blend = (ctx.blend.BlendEnable != 0);
        ctd.blend_state.src_color_blendfactor = SdlGpuStateUtils::ConvertBlendArg(ctx.blend.SrcBlend);
        ctd.blend_state.dst_color_blendfactor = SdlGpuStateUtils::ConvertBlendArg(ctx.blend.DestBlend);
        ctd.blend_state.color_blend_op = SdlGpuStateUtils::ConvertBlendOp(ctx.blend.BlendOp);
        ctd.blend_state.src_alpha_blendfactor = SdlGpuStateUtils::ConvertBlendArg(ctx.blend.SrcBlendAlpha);
        ctd.blend_state.dst_alpha_blendfactor = SdlGpuStateUtils::ConvertBlendArg(ctx.blend.DestBlendAlpha);
        ctd.blend_state.alpha_blend_op = SdlGpuStateUtils::ConvertBlendOp(ctx.blend.BlendOpAlpha);
        ctd.blend_state.enable_color_write_mask = true;
        ctd.blend_state.color_write_mask = write_mask;
        pso_desc.color_targets.push_back(ctd);
    }

    if (in.zb)
    {
        pso_desc.has_depth_stencil_target = true;
        if (const auto* meta = HW.FindTextureMeta(in.zb))
            pso_desc.depth_stencil_format = meta->format;
        else
            pso_desc.depth_stencil_format = HW.DepthStencilFormat();
    }

    std::string pso_err;
    SDL_GPUGraphicsPipeline* pso = HW.PsoCache().GetOrCreate(pso_desc, &pso_err);
    if (!pso)
        return;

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
        SdlGpuSamplerKey skey{};
        ResolveTextureAndSampler(in, ctx, targets, true, rs, ps_stage, tex, skey);
        vs_bindings[rs.slot] = SDL_GPUTextureSamplerBinding{tex, HW.GetOrCreateSampler(skey)};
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
        SdlGpuSamplerKey skey{};
        ResolveTextureAndSampler(in, ctx, targets, false, rs, vs_stage, tex, skey);
        ps_bindings[rs.slot] = SDL_GPUTextureSamplerBinding{tex, HW.GetOrCreateSampler(skey)};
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
