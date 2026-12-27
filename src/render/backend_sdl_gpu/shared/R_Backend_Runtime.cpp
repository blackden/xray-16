#include "stdafx.h"
#pragma hdrstop

#include "LightTrack.h"
#include "Include/xrRender/IRenderable.h"

namespace xray::render::RENDER_NAMESPACE
{
void CBackend::OnFrameEnd()
{
    Invalidate();
}

void CBackend::OnFrameBegin()
{
    PGO(Msg("PGO:*****frame[%d]*****", RDevice().dwFrame));

#ifndef USE_DX9
    Invalidate();
    // DX9 sets base rt and base zb by default
#ifndef USE_OGL
    // XXX: Getting broken HUD hands for OpenGL after calling rmNormal()
    RImplementation.rmNormal(*this);
#else
    set_FB(HW.pFB);
#endif
    set_RT(RImplementation.Target->get_base_rt());
    set_ZB(RImplementation.Target->get_base_zb());
#endif

    ZeroMemory(&stat, sizeof(stat));
    set_Stencil(FALSE);
}

void CBackend::Invalidate()
{
    pRT[0] = 0;
    pRT[1] = 0;
    pRT[2] = 0;
    pRT[3] = 0;
    pZB = 0;
#if defined(USE_OGL)
    pFB = 0;
    pp = 0;
#endif

    decl = nullptr;
    vb = 0;
    ib = 0;
    vb_stride = 0;

    state = nullptr;
    ps = 0;
    vs = 0;
    DX11_ONLY(gs = NULL);
    ctable = nullptr;
    last_const_rt_w = 0;
    last_const_rt_h = 0;

    T = nullptr;
    M = nullptr;
    C = nullptr;

    alpha_ref = u32(-1);
    stencil_enable = u32(-1);
    stencil_func = u32(-1);
    stencil_ref = u32(-1);
    stencil_mask = u32(-1);
    stencil_writemask = u32(-1);
    stencil_fail = u32(-1);
    stencil_pass = u32(-1);
    stencil_zfail = u32(-1);
    cull_mode = u32(-1);
    cull_mode_override = CULL_NONE;
    cull_mode_override_enabled = false;
    fill_mode = u32(-1);
    z_enable = u32(-1);
    z_func = u32(-1);
    colorwrite_mask = u32(-1);

    // Since constant buffers are unmapped (for DirecX 10)
    // transform setting handlers should be unmapped too.
    xforms.unmap();

    for (u32 ps_it = 0; ps_it < CTexture::mtMaxPixelShaderTextures;)
        textures_ps[ps_it++] = nullptr;
    for (u32 vs_it = 0; vs_it < CTexture::mtMaxVertexShaderTextures;)
        textures_vs[vs_it++] = nullptr;
    for (auto& matrix : matrices)
        matrix = nullptr;
#if defined(USE_SDL_GPU)
    constants.mark_dirty();
    HW.MutableState(context_id).Reset();
#endif
}

void CBackend::set_ClipPlanes(u32 _enable, Fplane* _planes /*=NULL */, u32 count /* =0*/)
{
#if defined(USE_OGL) || defined(USE_SDL_GPU)
    // TODO: DX11: Implement in the corresponding vertex shaders
    // Use this to set up location, were shader setup code will get data
    // VERIFY(!"CBackend::set_ClipPlanes not implemented!");
    UNUSED(_enable);
    UNUSED(_planes);
    UNUSED(count);
    return;
#else
#error No graphics API selected or enabled!
#endif
}

void CBackend::set_ClipPlanes(u32 _enable, Fmatrix* _xform /*=NULL */, u32 fmask /* =0xff */)
{
    if (0 == HW.Caps.geometry.dwClipPlanes)
        return;
    if (!_enable)
    {
#if defined(USE_OGL) || defined(USE_SDL_GPU)
        // TODO: DX11: Implement in the corresponding vertex shaders
        // Use this to set up location, were shader setup code will get data
        // VERIFY(!"CBackend::set_ClipPlanes not implemented!");
#else
#error No graphics API selected or enabled!
#endif
        return;
    }
    VERIFY(_xform && fmask);
    CFrustum F;
    F.CreateFromMatrix(*_xform, fmask);
    set_ClipPlanes(_enable, F.planes, F.p_count);
}

void CBackend::set_Textures(STextureList* textures_list)
{
    // TODO: expose T invalidation method
    // if (T == textures_list) // disabled due to cases when the set of resources the same, but different srv is need to
    // be bind
    //    return;
    T = textures_list;
    bool ps_touched[CTexture::mtMaxPixelShaderTextures]{};
    bool vs_touched[CTexture::mtMaxVertexShaderTextures]{};
    auto it = textures_list->begin();
    const auto end = textures_list->end();

    for (; it != end; ++it)
    {
        std::pair<u32, ref_texture>& loader = *it;
        u32 load_id = loader.first;
        CTexture* load_surf = loader.second._get();
        // if (load_id < 256) {
        if (load_id < CTexture::rstVertex)
        {
            // Set up pixel shader resources
            VERIFY(load_id < CTexture::mtMaxPixelShaderTextures);
            ps_touched[load_id] = true;
            if (textures_ps[load_id] != load_surf || (load_surf && (load_surf->last_slice != load_surf->curr_slice)))
            {
                textures_ps[load_id] = load_surf;
                stat.textures++;

                if (load_surf)
                {
                    PGO(Msg("PGO:tex%d:%s", load_id, load_surf->cName.c_str()));
                    load_surf->bind(*this, load_id);
                    // load_surf->Apply(load_id);
                    load_surf->last_slice = load_surf->curr_slice;
                }
            }
        }
        else
        {
            // Set up vertex shader resources
            VERIFY(load_id < u32(CTexture::rstVertex) + u32(CTexture::mtMaxVertexShaderTextures));

            // vertex only //d-map or vertex
            u32 load_id_remapped = load_id - CTexture::rstVertex;
            vs_touched[load_id_remapped] = true;
            if (textures_vs[load_id_remapped] != load_surf)
            {
                textures_vs[load_id_remapped] = load_surf;
                stat.textures++;

                if (load_surf)
                {
                    PGO(Msg("PGO:tex%d:%s", load_id, load_surf->cName.c_str()));
                    load_surf->bind(*this, load_id);
                    // load_surf->Apply(load_id);
                }
            }
        }
    }

    // clear all untouched stages (including interior gaps) (PS)
    for (int ps_it = 0; ps_it < CTexture::mtMaxPixelShaderTextures; ps_it++)
    {
        if (ps_touched[ps_it] || !textures_ps[ps_it])
            continue;

        textures_ps[ps_it] = nullptr;
#if defined(USE_OGL)
        CHK_GL(glActiveTexture(GL_TEXTURE0 + ps_it));
        CHK_GL(glBindTexture(GL_TEXTURE_2D, 0));
        if (RImplementation.o.msaa)
            CHK_GL(glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, 0));
        CHK_GL(glBindTexture(GL_TEXTURE_3D, 0));
        CHK_GL(glBindTexture(GL_TEXTURE_CUBE_MAP, 0));
#elif defined(USE_SDL_GPU)
        // Stage binding is captured per-draw from textures_ps[].
#else
#error No graphics API selected or enabled!
#endif
    }
    // clear all untouched stages (including interior gaps) (VS)
    for (int vs_it = 0; vs_it < CTexture::mtMaxVertexShaderTextures; vs_it++)
    {
        if (vs_touched[vs_it] || !textures_vs[vs_it])
            continue;

        textures_vs[vs_it] = nullptr;
#if defined(USE_OGL)
        CHK_GL(glActiveTexture(GL_TEXTURE0 + CTexture::rstVertex + vs_it));
        CHK_GL(glBindTexture(GL_TEXTURE_2D, 0));
        if (RImplementation.o.msaa)
            CHK_GL(glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, 0));
        CHK_GL(glBindTexture(GL_TEXTURE_3D, 0));
        CHK_GL(glBindTexture(GL_TEXTURE_CUBE_MAP, 0));
#elif defined(USE_SDL_GPU)
        // Stage binding is captured per-draw from textures_vs[].
#else
#error No graphics API selected or enabled!
#endif
    }
}

void CBackend::SetupStates()
{
    set_CullMode(CULL_CCW);
#if defined(USE_OGL) || defined(USE_SDL_GPU)
    // TODO: OGL: Implement SetupStates().
#else
#error No graphics API selected or enabled!
#endif
}

// Device dependance
void CBackend::OnDeviceCreate()
{
    ZoneScoped;

    // Debug Draw
    InitializeDebugDraw();

    // invalidate caching
    Invalidate();
}

void CBackend::OnDeviceDestroy()
{
    // Debug Draw
    DestroyDebugDraw();
}

void CBackend::apply_lmaterial()
{
    R_constant* C = get_c(c_sbase)._get(); // get sampler
    if (!C)
        return;

    VERIFY(RC_dest_sampler == C->destination);
#if defined(USE_OGL) || defined(USE_SDL_GPU)
    VERIFY(RC_sampler == C->type);
#else
#error No graphics API selected or enabled!
#endif

    CTexture* T = get_ActiveTexture(u32(C->samp.index));
    VERIFY(T);
    float mtl = T->m_material;
#ifdef DEBUG
    if (ps_r2_ls_flags.test(R2FLAG_GLOBALMATERIAL))
        mtl = ps_r2_gmaterial;
#endif
    hemi.set_material(o_hemi, o_sun, 0, (mtl + .5f) / 4.f);
    hemi.set_pos_faces(o_hemi_cube[CROS_impl::CUBE_FACE_POS_X], o_hemi_cube[CROS_impl::CUBE_FACE_POS_Y],
                       o_hemi_cube[CROS_impl::CUBE_FACE_POS_Z]);
    hemi.set_neg_faces(o_hemi_cube[CROS_impl::CUBE_FACE_NEG_X], o_hemi_cube[CROS_impl::CUBE_FACE_NEG_Y],
                       o_hemi_cube[CROS_impl::CUBE_FACE_NEG_Z]);
}
} // namespace xray::render::RENDER_NAMESPACE
