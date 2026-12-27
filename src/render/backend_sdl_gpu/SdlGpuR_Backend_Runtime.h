#pragma once

#include "SdlGpuShaderCensus.hpp"
#include "SdlGpuState.h"

namespace xray::render::RENDER_NAMESPACE
{
struct SdlGpuDrawInputs
{
    u32 context_id{};
    SDL_GPUTexture* rt[4]{};
    SDL_GPUTexture* zb{};
    SDeclaration* decl{};
    SDL_GPUBuffer* vb{};
    u32 vb_stride{};
    SDL_GPUBuffer* ib{};
    SDL_GPUShader* vs{};
    SDL_GPUShader* ps{};
    CTexture* const* textures_vs{};
    CTexture* const* textures_ps{};
    R_constants* constants{};
    u32 cull_mode{};
    u32 fill_mode{};
    u32 z_enable{};
    u32 z_func{};
    u32 colorwrite_mask{};
    u32 stencil_enable{};
    u32 stencil_func{};
    u32 stencil_ref{};
    u32 stencil_mask{};
    u32 stencil_writemask{};
    u32 stencil_fail{};
    u32 stencil_pass{};
    u32 stencil_zfail{};
    D3DPRIMITIVETYPE prim_type{D3DPT_TRIANGLELIST};
    bool indexed{};
    u32 base_v{};
    u32 start_v{};
    u32 count_v{};
    u32 start_i{};
    u32 prim_count{};
};

void SdlGpuExecuteDraw(const SdlGpuDrawInputs& inputs);

IC SDL_GPUPrimitiveType TranslateTopology(D3DPRIMITIVETYPE T)
{
    switch (T)
    {
    case D3DPT_POINTLIST:
        return SDL_GPU_PRIMITIVETYPE_POINTLIST;
    case D3DPT_LINELIST:
        return SDL_GPU_PRIMITIVETYPE_LINELIST;
    case D3DPT_LINESTRIP:
        return SDL_GPU_PRIMITIVETYPE_LINESTRIP;
    case D3DPT_TRIANGLESTRIP:
        return SDL_GPU_PRIMITIVETYPE_TRIANGLESTRIP;
    case D3DPT_TRIANGLELIST:
    default:
        return SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    }
}

IC u32 GetIndexCount(D3DPRIMITIVETYPE T, u32 iPrimitiveCount)
{
    switch (T)
    {
    case D3DPT_POINTLIST:
        return iPrimitiveCount;
    case D3DPT_LINELIST:
        return iPrimitiveCount * 2;
    case D3DPT_LINESTRIP:
        return iPrimitiveCount + 1;
    case D3DPT_TRIANGLELIST:
        return iPrimitiveCount * 3;
    case D3DPT_TRIANGLESTRIP:
        return iPrimitiveCount + 2;
    default:
        NODEFAULT;
#ifdef DEBUG
        return 0;
#endif
    }
}

IC void CBackend::set_xform(u32 /*ID*/, const Fmatrix& /*M*/)
{
    stat.xforms++;
}

IC void CBackend::set_RT(SDL_GPUTexture* RT, u32 ID)
{
    VERIFY(ID < 4);
    if (RT != pRT[ID])
    {
        PGO(Msg("PGO:setRT"));
        stat.target_rt++;
        pRT[ID] = RT;
    }
    if (ID == 0 && RT != nullptr)
    {
        if (const auto* meta = HW.FindTextureMeta(RT))
        {
            curr_rt_width = meta->width;
            curr_rt_height = meta->height;
        }
    }
}

IC void CBackend::set_ZB(SDL_GPUTexture* ZB)
{
    if (ZB != pZB)
    {
        PGO(Msg("PGO:setZB"));
        stat.target_zb++;
        pZB = ZB;
    }
    if (pRT[0] == nullptr && ZB != nullptr)
    {
        if (const auto* meta = HW.FindTextureMeta(ZB))
        {
            curr_rt_width = meta->width;
            curr_rt_height = meta->height;
        }
    }
}

IC void CBackend::ClearRT(SDL_GPUTexture* rt, const Fcolor& color)
{
    if (!rt)
        return;
    const SDL_FColor c{color.r, color.g, color.b, color.a};
    HW.Tape().RecordClearRT(rt, c);
}

IC void CBackend::ClearZB(SDL_GPUTexture* zb, float depth)
{
    if (!zb)
        return;
    HW.Tape().RecordClearZB(zb, depth, false, 0);
}

IC void CBackend::ClearZB(SDL_GPUTexture* zb, float depth, u8 stencil)
{
    if (!zb)
        return;
    HW.Tape().RecordClearZB(zb, depth, true, stencil);
}

IC bool CBackend::ClearRTRect(SDL_GPUTexture* rt, const Fcolor& color, size_t numRects, const Irect* /*rects*/)
{
    if (!rt || numRects == 0)
        return false;
    ClearRT(rt, color);
    return true;
}

IC bool CBackend::ClearZBRect(SDL_GPUTexture* zb, float depth, size_t numRects, const Irect* /*rects*/)
{
    if (!zb || numRects == 0)
        return false;
    ClearZB(zb, depth);
    return true;
}

ICF void CBackend::set_Format(SDeclaration* _decl)
{
    if (decl != _decl)
    {
        PGO(Msg("PGO:v_format:%p", _decl));
#ifdef DEBUG
        stat.decl++;
#endif
        decl = _decl;
    }
}

ICF void CBackend::set_PS(SDL_GPUShader* _ps, LPCSTR _n)
{
    if (ps != _ps)
    {
        PGO(Msg("PGO:Pshader:%p,%s", _ps, _n ? _n : ""));
        stat.ps++;
        ps = _ps;
#ifdef DEBUG
        ps_name = _n;
#else
        UNUSED(_n);
#endif
    }
}

ICF void CBackend::set_GS(SDL_GPUShader* _gs, LPCSTR _n)
{
    if (gs != _gs)
    {
        PGO(Msg("PGO:Gshader:%p,%s", _gs, _n ? _n : ""));
        stat.gs++;
        gs = _gs;
#ifdef DEBUG
        gs_name = _n;
#else
        UNUSED(_n);
#endif
    }
}

ICF void CBackend::set_VS(SDL_GPUShader* _vs, LPCSTR _n)
{
    if (vs != _vs)
    {
        PGO(Msg("PGO:Vshader:%p,%s", _vs, _n ? _n : ""));
        stat.vs++;
        vs = _vs;
#ifdef DEBUG
        vs_name = _n;
#else
        UNUSED(_n);
#endif
    }
}

ICF void CBackend::set_VS(ref_vs& _vs)
{
    set_VS(_vs->sh, _vs->cName.c_str());
}

ICF void CBackend::set_Vertices(SDL_GPUBuffer* _vb, u32 _vb_stride)
{
    if (vb != _vb || vb_stride != _vb_stride)
    {
        PGO(Msg("PGO:VB:%p,%u", _vb, _vb_stride));
#ifdef DEBUG
        stat.vb++;
#endif
        vb = _vb;
        vb_stride = _vb_stride;
    }
}

ICF void CBackend::set_Indices(SDL_GPUBuffer* _ib)
{
    if (ib != _ib)
    {
        PGO(Msg("PGO:IB:%p", _ib));
#ifdef DEBUG
        stat.ib++;
#endif
        ib = _ib;
    }
}

IC void CBackend::set_Geometry(SGeometry* _geom)
{
    set_Format(_geom->dcl._get());
    set_Vertices(_geom->vb, _geom->vb_stride);
    set_Indices(_geom->ib);
}

ICF void CBackend::Render(D3DPRIMITIVETYPE T, u32 baseV, u32 startV, u32 countV, u32 startI, u32 PC)
{
    stat.render.calls++;
    stat.render.verts += countV;
    stat.render.polys += PC;
    constants.flush();

    SdlGpuDrawInputs in{};
    in.context_id = context_id;
    for (u32 i = 0; i < 4; ++i)
        in.rt[i] = pRT[i];
    in.zb = pZB;
    in.decl = decl;
    in.vb = vb;
    in.vb_stride = vb_stride;
    in.ib = ib;
    in.vs = vs;
    in.ps = ps;
    in.textures_vs = textures_vs;
    in.textures_ps = textures_ps;
    in.constants = &constants;
    in.cull_mode = get_CullMode();
    in.fill_mode = fill_mode;
    in.z_enable = z_enable;
    in.z_func = z_func;
    in.colorwrite_mask = colorwrite_mask;
    in.stencil_enable = stencil_enable;
    in.stencil_func = stencil_func;
    in.stencil_ref = stencil_ref;
    in.stencil_mask = stencil_mask;
    in.stencil_writemask = stencil_writemask;
    in.stencil_fail = stencil_fail;
    in.stencil_pass = stencil_pass;
    in.stencil_zfail = stencil_zfail;
    in.prim_type = T;
    in.indexed = true;
    in.base_v = baseV;
    in.start_v = startV;
    in.count_v = countV;
    in.start_i = startI;
    in.prim_count = PC;

    SdlGpuExecuteDraw(in);
    PGO(Msg("PGO:DIP:%uv/%uf", countV, PC));
}

ICF void CBackend::Render(D3DPRIMITIVETYPE T, u32 startV, u32 PC)
{
    const u32 countV = GetIndexCount(T, PC);
    stat.render.calls++;
    stat.render.verts += countV;
    stat.render.polys += PC;
    constants.flush();

    SdlGpuDrawInputs in{};
    in.context_id = context_id;
    for (u32 i = 0; i < 4; ++i)
        in.rt[i] = pRT[i];
    in.zb = pZB;
    in.decl = decl;
    in.vb = vb;
    in.vb_stride = vb_stride;
    in.ib = ib;
    in.vs = vs;
    in.ps = ps;
    in.textures_vs = textures_vs;
    in.textures_ps = textures_ps;
    in.constants = &constants;
    in.cull_mode = get_CullMode();
    in.fill_mode = fill_mode;
    in.z_enable = z_enable;
    in.z_func = z_func;
    in.colorwrite_mask = colorwrite_mask;
    in.stencil_enable = stencil_enable;
    in.stencil_func = stencil_func;
    in.stencil_ref = stencil_ref;
    in.stencil_mask = stencil_mask;
    in.stencil_writemask = stencil_writemask;
    in.stencil_fail = stencil_fail;
    in.stencil_pass = stencil_pass;
    in.stencil_zfail = stencil_zfail;
    in.prim_type = T;
    in.indexed = false;
    in.start_v = startV;
    in.count_v = countV;
    in.prim_count = PC;

    SdlGpuExecuteDraw(in);
    PGO(Msg("PGO:DIP:%uv/%uf", countV, PC));
}

IC void CBackend::set_Scissor(const Irect* R)
{
    auto& s = HW.MutableState(context_id);
    if (R)
    {
        const u32 rt_w = curr_rt_width ? curr_rt_width : CHW::GetSurfaceSize().first;
        const u32 rt_h = curr_rt_height ? curr_rt_height : CHW::GetSurfaceSize().second;

        // Offscreen RTs preserve GL FBO orientation (row 0 == bottom), so invert Y.
        const int raw_x = R->left;
        const int raw_y = static_cast<int>(rt_h) - R->bottom;
        const int raw_w = R->width();
        const int raw_h = R->height();

        const int x = std::max(0, std::min(raw_x, static_cast<int>(rt_w)));
        const int y = std::max(0, std::min(raw_y, static_cast<int>(rt_h)));
        const int max_w = std::max(0, static_cast<int>(rt_w) - x);
        const int max_h = std::max(0, static_cast<int>(rt_h) - y);
        const int w = std::max(0, std::min(raw_w - (x - raw_x), max_w));
        const int h = std::max(0, std::min(raw_h - (y - raw_y), max_h));

        s.has_scissor = true;
        s.scissor = SDL_Rect{x, y, w, h};
    }
    else
    {
        s.has_scissor = false;
    }
}

IC void CBackend::SetViewport(const D3D_VIEWPORT& viewport) const
{
    auto& s = HW.MutableState(context_id);
    s.has_viewport = true;
    s.viewport.x = viewport.TopLeftX;
    s.viewport.y = viewport.TopLeftY;
    s.viewport.w = viewport.Width;
    s.viewport.h = viewport.Height;
    s.viewport.min_depth = viewport.MinDepth;
    s.viewport.max_depth = viewport.MaxDepth;
}

IC void CBackend::set_Stencil(u32 _enable, u32 _func, u32 _ref, u32 _mask, u32 _writemask, u32 _fail, u32 _pass,
                              u32 _zfail)
{
    stencil_enable = _enable;
    stencil_func = _func;
    stencil_ref = _ref;
    stencil_mask = _mask;
    stencil_writemask = _writemask;
    stencil_fail = _fail;
    stencil_pass = _pass;
    stencil_zfail = _zfail;
}

IC void CBackend::set_Z(u32 _enable)
{
    z_enable = _enable;
}

IC void CBackend::set_ZFunc(u32 _func)
{
    z_func = _func;
}

IC void CBackend::set_AlphaRef(u32 _value)
{
    alpha_ref = _value;
}

IC void CBackend::set_ColorWriteEnable(u32 _mask)
{
    colorwrite_mask = _mask;
}

ICF void CBackend::set_CullMode(u32 _mode)
{
    cull_mode = _mode;
}

ICF void CBackend::set_CullModeOverride(bool enable, u32 mode)
{
    cull_mode_override_enabled = enable;
    cull_mode_override = mode;
}

ICF void CBackend::set_FillMode(u32 _mode)
{
    fill_mode = _mode;
}

ICF void CBackend::SetTextureFactor(u32 /*factor*/) const {}
ICF void CBackend::SetAmbient(u32 /*factor*/) const {}

IC void CBackend::refresh_screen_res()
{
    if (ref_constant sr = get_c("screen_res"); sr && sr->handler)
    {
        sr->handler->setup(*this, sr._get());
        last_const_rt_w = curr_rt_width;
        last_const_rt_h = curr_rt_height;
    }
}

IC void CBackend::set_Constants(R_constant_table* C)
{
    if (ctable == C)
    {
        if (C && (curr_rt_width != last_const_rt_w || curr_rt_height != last_const_rt_h))
        {
            refresh_screen_res();
            last_const_rt_w = curr_rt_width;
            last_const_rt_h = curr_rt_height;
        }
        return;
    }
    ctable = C;
    xforms.unmap();
    hemi.unmap();
    tree.unmap();
    if (nullptr == C)
    {
        last_const_rt_w = 0;
        last_const_rt_h = 0;
        return;
    }

    PGO(Msg("PGO:c-table"));
    for (auto& Cs : C->table)
        if (Cs->handler)
            Cs->handler->setup(*this, Cs._get());
    last_const_rt_w = curr_rt_width;
    last_const_rt_h = curr_rt_height;
}

IC void CBackend::set_pass_targets(const ref_rt& _1, const ref_rt& _2, const ref_rt& _3, const ref_rt& zb)
{
    if (_1)
    {
        curr_rt_width = _1->dwWidth;
        curr_rt_height = _1->dwHeight;
    }
    else if (zb)
    {
        curr_rt_width = zb->dwWidth;
        curr_rt_height = zb->dwHeight;
    }

    set_RT(_1 ? _1->pRT : nullptr, 0);
    set_RT(_2 ? _2->pRT : nullptr, 1);
    set_RT(_3 ? _3->pRT : nullptr, 2);
    set_RT(nullptr, 3);
    set_ZB(zb ? zb->pZRT : nullptr);

    const D3D_VIEWPORT viewport = {0, 0, curr_rt_width, curr_rt_height, 0.f, 1.f};
    SetViewport(viewport);
    refresh_screen_res();
}
} // namespace xray::render::RENDER_NAMESPACE
