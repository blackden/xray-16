#include "stdafx.h"
#pragma hdrstop

#include "shared/ResourceManager.h"
#include "shared/tss.h"
#include "shared/Blender.h"
#include "shared/Blender_Recorder.h"
#include "shared/BufferUtils.h"
#include "shared/HOM.h"
#include "shared/ETextureParams.h"
#include "shared/SkeletonCustom.h"
#include "shared/FSkinnedTypes.h"
#include "shared/ShaderResourceTraits.h"
#include "shared/dxRainRender.h"
#include "deferred/r2_R_sun_support.h"
#include "SdlGpuShaderCensus.hpp"
#include "SdlGpuTextureUtils.hpp"
#include "render/backend_sdl_gpu/SdlGpuBackend.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <new>

namespace xray::render::RENDER_NAMESPACE
{
SPass* CResourceManager::_CreatePass(const SPass& proto)
{
    for (SPass* pass : v_passes)
        if (pass->equal(proto))
            return pass;

    SPass* P = v_passes.emplace_back(xr_new<SPass>());
    P->dwFlags |= xr_resource_flagged::RF_REGISTERED;
    P->state = proto.state;
    P->ps = proto.ps;
    P->vs = proto.vs;
    P->gs = proto.gs;
    P->constants = proto.constants;
    P->T = proto.T;
#ifdef _EDITOR
    P->M = proto.M;
#endif
    P->C = proto.C;
    return P;
}

SDeclaration* CResourceManager::_CreateDecl(const D3DVERTEXELEMENT9* dcl)
{
    for (SDeclaration* D : v_declarations)
    {
        if (!D->dcl_code.empty() && dcl_equal(dcl, &D->dcl_code.front()))
            return D;
    }

    SDeclaration* D = v_declarations.emplace_back(xr_new<SDeclaration>());
    const u32 dcl_size = GetDeclLength(dcl) + 1;
    D->dcl_code.assign(dcl, dcl + dcl_size);
    ConvertVertexDeclaration(dcl, D);
    D->dwFlags |= xr_resource_flagged::RF_REGISTERED;
    return D;
}

SVS* CResourceManager::_CreateVS(cpcstr shader, u32 flags /*= 0*/)
{
    string_path name;
    xr_strcpy(name, shader);
    switch (RImplementation.m_skinning)
    {
    case 0:
        xr_strcat(name, "_0");
        break;
    case 1:
        xr_strcat(name, "_1");
        break;
    case 2:
        xr_strcat(name, "_2");
        break;
    case 3:
        xr_strcat(name, "_3");
        break;
    case 4:
        xr_strcat(name, "_4");
        break;
    default:
        break;
    }

    SVS* res = CreateShader<SVS>(name, shader, flags);
    if (res && res->sh)
        ShaderCensusRegisterVS(res->sh, shader);
    return res;
}

void CResourceManager::_DeleteVS(const SVS* vs)
{
    if (vs && vs->sh)
    {
        ShaderCensusUnregisterVS(vs->sh);
        HW.UnregisterShaderMeta(vs->sh);
    }
    DestroyShader(vs);
}

SPS* CResourceManager::_CreatePS(LPCSTR _name)
{
    string_path name;
    xr_strcpy(name, _name);
    switch (RImplementation.m_MSAASample)
    {
    case 0:
        xr_strcat(name, "_0");
        break;
    case 1:
        xr_strcat(name, "_1");
        break;
    case 2:
        xr_strcat(name, "_2");
        break;
    case 3:
        xr_strcat(name, "_3");
        break;
    case 4:
        xr_strcat(name, "_4");
        break;
    case 5:
        xr_strcat(name, "_5");
        break;
    case 6:
        xr_strcat(name, "_6");
        break;
    case 7:
        xr_strcat(name, "_7");
        break;
    default:
        break;
    }

    SPS* res = CreateShader<SPS>(name, _name);
    if (res && res->sh)
        ShaderCensusRegisterPS(res->sh, _name);
    return res;
}

void CResourceManager::_DeletePS(const SPS* ps)
{
    if (ps && ps->sh)
    {
        ShaderCensusUnregisterPS(ps->sh);
        HW.UnregisterShaderMeta(ps->sh);
    }
    DestroyShader(ps);
}

SGS* CResourceManager::_CreateGS(LPCSTR Name)
{
    return CreateShader<SGS>(Name);
}

void CResourceManager::_DeleteGS(const SGS* gs)
{
    DestroyShader(gs);
}

SHS* CResourceManager::_CreateHS(LPCSTR Name)
{
    return CreateShader<SHS>(Name);
}

void CResourceManager::_DeleteHS(const SHS* HS)
{
    DestroyShader(HS);
}

SDS* CResourceManager::_CreateDS(LPCSTR Name)
{
    return CreateShader<SDS>(Name);
}

void CResourceManager::_DeleteDS(const SDS* DS)
{
    DestroyShader(DS);
}

SCS* CResourceManager::_CreateCS(LPCSTR Name)
{
    return CreateShader<SCS>(Name);
}

void CResourceManager::_DeleteCS(const SCS* CS)
{
    DestroyShader(CS);
}

bool VerifyResourceMemberAlignment()
{
    static_assert(alignof(SDeclaration) >= alignof(xr_vector<VertexElement>));
    static_assert(alignof(SDeclaration) >= alignof(xr_vector<SDL_GPUVertexAttribute>));
    static_assert(alignof(SVS) >= alignof(R_constant_table));
    static_assert(alignof(SPS) >= alignof(R_constant_table));
    static_assert(alignof(SState) >= alignof(SimulatorStates));
    static_assert(alignof(ShaderElement) >= alignof(svector<ref_pass, SHADER_PASSES_MAX>));
    static_assert(alignof(CBlender_Compile) >= alignof(R_constant_table));
    static_assert(alignof(STextureParams) >= alignof(shared_str));

    auto* raw_decl = static_cast<SDeclaration*>(Memory.mem_alloc(sizeof(SDeclaration)));
    SDeclaration* decl = new (raw_decl) SDeclaration();
    const bool decl_attrs_aligned =
        (reinterpret_cast<std::uintptr_t>(&decl->gpu_attrs) % alignof(decltype(decl->gpu_attrs))) == 0;
    const bool decl_code_aligned =
        (reinterpret_cast<std::uintptr_t>(&decl->dcl_code) % alignof(decltype(decl->dcl_code))) == 0;

    static constexpr D3DVERTEXELEMENT9 kPosDecl[] = {
        {0, 0, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0},
        D3DDECL_END(),
    };
    const u32 dcl_size = GetDeclLength(kPosDecl) + 1;
    decl->dcl_code.assign(kPosDecl, kPosDecl + dcl_size);
    ConvertVertexDeclaration(kPosDecl, decl);
    const bool decl_ok = decl_attrs_aligned && decl_code_aligned && decl->dcl_code.size() == 2 &&
                         decl->gpu_attrs.size() == 1 && decl->vertex_stride == 12u;
    using dcl_vec_t = decltype(decl->dcl_code);
    using attr_vec_t = decltype(decl->gpu_attrs);
    decl->dcl_code.~dcl_vec_t();
    decl->gpu_attrs.~attr_vec_t();
    Memory.mem_free(raw_decl);

    auto* raw_se = static_cast<ShaderElement*>(Memory.mem_alloc(sizeof(ShaderElement)));
    ShaderElement* se = new (raw_se) ShaderElement();
    const bool se_aligned = (reinterpret_cast<std::uintptr_t>(&se->passes) % alignof(decltype(se->passes))) == 0;
    const bool se_ok = se_aligned && se->passes.empty();
    using pass_vec_t = decltype(se->passes);
    se->passes.~pass_vec_t();
    Memory.mem_free(raw_se);

    auto check_tex_params = [](STextureParams& tp) -> bool
    {
        const bool aligned = (reinterpret_cast<std::uintptr_t>(&tp.detail_name) % alignof(shared_str)) == 0 &&
                             (reinterpret_cast<std::uintptr_t>(&tp.bump_name) % alignof(shared_str)) == 0 &&
                             (reinterpret_cast<std::uintptr_t>(&tp.ext_normal_map_name) % alignof(shared_str)) == 0;
        tp.detail_name = tp.bump_name;
        if (g_pStringContainer)
            tp.detail_name = "detail_test";
        tp.Clear();
        return aligned && !tp.detail_name && !tp.bump_name && !tp.ext_normal_map_name &&
               tp.flags.is(STextureParams::flGenerateMipMaps | STextureParams::flDitherColor) &&
               tp.mip_filter == STextureParams::kMIPFilterBox && tp.detail_scale == 1.0f &&
               tp.bump_mode == STextureParams::tbmNone && tp.material == STextureParams::tmBlin_Phong;
    };
    STextureParams tex_stack;
    auto tex_heap = std::make_unique<STextureParams>();
    const bool tex_ok = check_tex_params(tex_stack) && check_tex_params(*tex_heap);

    ref_matrix_list null_m;
    ref_ctable null_c;
    ref_texture_list null_t;
    ref_pass null_p;
    ref_selement null_e;
    ref_shader null_s;
    ref_state null_st;
    ref_geom null_g;
    const bool null_resptr_ok = null_m._get() == nullptr && null_c._get() == nullptr && null_t._get() == nullptr &&
                                null_p._get() == nullptr && null_e._get() == nullptr && null_s._get() == nullptr &&
                                null_st._get() == nullptr && null_g._get() == nullptr;
    auto backend = std::make_unique<CBackend>();
    backend->set_Matrices(null_m);
    backend->set_Constants(null_c);

    const float qnan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    s16 qp = 42;
    q_P(qp, -qnan);
    const bool qp_nan_ok = (qp == 0);
    q_P(qp, 1e20f);
    const bool qp_hi_ok = (qp == 32767);
    s16 qtc = 42;
    q_tc(qtc, qnan);
    const bool qtc_nan_ok = (qtc == 0);
    q_tc(qtc, -1e20f);
    const bool qtc_lo_ok = (qtc == -32768);
    const bool qn_ok = q_N(-qnan) == 0 && q_N(inf) == 0 && q_N(-inf) == 0 && q_N(1e20f) == 255 && q_N(-1e20f) == 0;
    vertHW_2W<s16> hw2{};
    hw2.set(Fvector{qnan, 0.f, 0.f}, Fvector{-qnan, inf, -inf}, Fvector{1.f, 0.f, 0.f}, Fvector{0.f, 1.f, 0.f},
            Fvector2{qnan, 0.f}, 0, 0, qnan);
    const bool quant_ok = qp_nan_ok && qp_hi_ok && qtc_nan_ok && qtc_lo_ok && qn_ok && hw2.Position[0] == 0;

    CHWCaps caps{};
    caps.Update();
    const bool caps_ok = caps.useCombinedSamplers && caps.geometry.bVTF;

    const bool gli_ok = SdlGpuTextureUtils::VerifyAlignedGliDdsLoad();
    const bool tex_conv_ok = SdlGpuTextureUtils::VerifySdlGpuTextureConversions();
    const bool hom_ok = VerifyUnalignedHomPolyRead();

    return decl_ok && se_ok && tex_ok && null_resptr_ok && quant_ok && caps_ok && gli_ok && tex_conv_ok && hom_ok;
}

bool VerifyScreenResRefreshOnRtSwitch()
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

    std::unique_ptr<CResourceManager> owned_res_mgr;
    if (!RImplementation.Resources)
    {
        owned_res_mgr = std::make_unique<CResourceManager>();
        RImplementation.Resources = owned_res_mgr.get();
    }
    struct ScopedResReset
    {
        bool active{};
        ~ScopedResReset()
        {
            if (active)
                RImplementation.Resources = nullptr;
        }
    } res_reset{owned_res_mgr != nullptr};

    ref_constant sr = xr_new<R_constant>();
    sr->name = "screen_res";
    sr->destination = RC_dest_vertex;
    sr->type = RC_float;
    sr->vs.cls = RC_1x4;
    sr->vs.location = 0;
    sr->handler = GetScreenResConstantSetup();

    ref_ctable ct = xr_new<R_constant_table>();
    ct->table.push_back(sr);

    auto read_vs_screen_res = [](const CBackend& b) -> std::array<float, 4>
    {
        std::array<float, 4> v{};
        std::memcpy(v.data(), b.Constants().vs_data(), sizeof(v));
        return v;
    };

    auto backend = std::make_unique<CBackend>();
    backend->curr_rt_width = 64;
    backend->curr_rt_height = 64;
    backend->set_Constants(ct);
    const auto v64 = read_vs_screen_res(*backend);
    const bool ok64 = (v64[0] == 64.f && v64[1] == 64.f && v64[2] == 1.f / 64.f && v64[3] == 1.f / 64.f);

    // 1. u_setrt -> set_Element with shared deduplicated R_constant_table* (64x64 -> 8x8).
    backend->MutableConstants().clear_vs_dirty();
    backend->curr_rt_width = 8;
    backend->curr_rt_height = 8;
    backend->set_Constants(ct);
    const bool dirty_on_shared_ctable = backend->Constants().vs_dirty();
    const auto v8 = read_vs_screen_res(*backend);
    const bool ok8 = (v8[0] == 8.f && v8[1] == 8.f && v8[2] == 0.125f && v8[3] == 0.125f);

    // 2. set_Element -> RT switch while ctable is already active (8x8 -> 1x1).
    backend->MutableConstants().clear_vs_dirty();
    backend->curr_rt_width = 1;
    backend->curr_rt_height = 1;
    backend->refresh_screen_res();
    const bool dirty_on_refresh = backend->Constants().vs_dirty();
    const auto v1 = read_vs_screen_res(*backend);
    const bool ok1 = (v1[0] == 1.f && v1[1] == 1.f && v1[2] == 1.f && v1[3] == 1.f);

    // 3. Invalidate() resets last_const_rt_w/h so next set_Constants refreshes even at new RT size.
    backend->MutableConstants().clear_vs_dirty();
    backend->Invalidate();
    backend->curr_rt_width = 16;
    backend->curr_rt_height = 16;
    backend->set_Constants(ct);
    const bool dirty_after_invalidate = backend->Constants().vs_dirty();
    const auto v16 = read_vs_screen_res(*backend);
    const bool ok16 = (v16[0] == 16.f && v16[1] == 16.f && v16[2] == 0.0625f && v16[3] == 0.0625f);

    return ok64 && dirty_on_shared_ctable && ok8 && dirty_on_refresh && ok1 && dirty_after_invalidate && ok16;
}

bool VerifyPosDecompressParamsAndTexgenParity()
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

    std::unique_ptr<CResourceManager> owned_res_mgr;
    if (!RImplementation.Resources)
    {
        owned_res_mgr = std::make_unique<CResourceManager>();
        RImplementation.Resources = owned_res_mgr.get();
    }
    struct ScopedResReset
    {
        bool active{};
        ~ScopedResReset()
        {
            if (active)
                RImplementation.Resources = nullptr;
        }
    } res_reset{owned_res_mgr != nullptr};

    struct LocalDeviceBacking
    {
        u32 dwWidth{1280u};
        u32 dwHeight{720u};
        u32 dwFrame{};
        u32 dwTimeGlobal{};
        u32 dwTimeContinual{};
        float fTimeDelta{};
        float fTimeGlobal{};
        bool b_is_Ready{true};
        Fvector vCameraPosition{};
        Fvector vCameraDirection{};
        Fvector vCameraTop{};
        Fvector vCameraRight{};
        Fvector vCameraPositionSaved{};
        Fvector vCameraDirectionSaved{};
        Fmatrix mView{};
        Fmatrix mInvView{};
        Fmatrix mProject{};
        Fmatrix mFullTransform{};
        Fmatrix mInvFullTransform{};
        float fFOV{67.5f};
        float fASPECT{16.0f / 9.0f};
        Flags32 device_flags{};
        DeviceMode device_mode{};
        int texture_lod{};
        float vis_distance{1.0f};
        Flags32 hud_flags{};
        bool is_rendering{};
        RenderDeviceState state{
            dwWidth,
            dwHeight,
            dwFrame,
            dwTimeGlobal,
            dwTimeContinual,
            fTimeDelta,
            fTimeGlobal,
            b_is_Ready,
            vCameraPosition,
            vCameraDirection,
            vCameraTop,
            vCameraRight,
            vCameraPositionSaved,
            vCameraDirectionSaved,
            mView,
            mInvView,
            mProject,
            mFullTransform,
            mInvFullTransform,
            fFOV,
            fASPECT,
            device_flags,
            device_mode,
            texture_lod,
            vis_distance,
            hud_flags,
            is_rendering,
        };
    };

    struct ScopedDeviceView
    {
        std::unique_ptr<LocalDeviceBacking> local_backing;
        RenderDeviceState* prev_state{g_device_state};
        float fov{};
        float aspect{};
        u32 width{};
        u32 height{};
        ScopedDeviceView()
        {
            if (!g_device_state)
            {
                local_backing = std::make_unique<LocalDeviceBacking>();
                g_device_state = &local_backing->state;
            }
            fov = RDevice().fFOV;
            aspect = RDevice().fASPECT;
            width = RDevice().dwWidth;
            height = RDevice().dwHeight;
            RDevice().fFOV = 67.5f;
            RDevice().fASPECT = 16.0f / 9.0f;
            RDevice().dwWidth = 1280u;
            RDevice().dwHeight = 720u;
        }
        ~ScopedDeviceView()
        {
            RDevice().fFOV = fov;
            RDevice().fASPECT = aspect;
            RDevice().dwWidth = width;
            RDevice().dwHeight = height;
            g_device_state = prev_state;
        }
    } dev_guard;

    ref_constant c_texgen = xr_new<R_constant>();
    c_texgen->name = "m_texgen";
    c_texgen->destination = RC_dest_vertex;
    c_texgen->type = RC_float;
    c_texgen->vs.cls = RC_4x4;
    c_texgen->vs.location = 0;
    c_texgen->handler = GetTexgenConstantSetup();

    ref_constant c_vptexgen = xr_new<R_constant>();
    c_vptexgen->name = "mVPTexgen";
    c_vptexgen->destination = RC_dest_vertex;
    c_vptexgen->type = RC_float;
    c_vptexgen->vs.cls = RC_4x4;
    c_vptexgen->vs.location = 64;
    c_vptexgen->handler = GetVpTexgenConstantSetup();

    ref_constant c_pos_decomp = xr_new<R_constant>();
    c_pos_decomp->name = "pos_decompression_params";
    c_pos_decomp->destination = RC_dest_pixel;
    c_pos_decomp->type = RC_float;
    c_pos_decomp->ps.cls = RC_1x4;
    c_pos_decomp->ps.location = 0;
    c_pos_decomp->handler = GetPosDecompressParamsConstantSetup();

    ref_ctable ct = xr_new<R_constant_table>();
    ct->table.push_back(c_texgen);
    ct->table.push_back(c_vptexgen);
    ct->table.push_back(c_pos_decomp);

    // Local identity matrix: global Fidentity is zero-initialized until Core._initialize() runs.
    Fmatrix id;
    id.identity();

    auto backend = std::make_unique<CBackend>();
    backend->xforms.set_W(id);
    backend->xforms.set_V(id);
    backend->xforms.set_P(id);
    backend->set_Constants(ct);

    auto verify_matrix_at = [&](size_t byte_offset) -> bool
    {
        std::array<float, 16> cols{};
        std::memcpy(cols.data(), backend->Constants().vs_data() + byte_offset, sizeof(cols));

        auto mul_clip = [&](float x, float y, float z, float w) -> std::array<float, 4>
        {
            std::array<float, 4> out{};
            for (int r = 0; r < 4; ++r)
                out[r] = cols[0 * 4 + r] * x + cols[1 * 4 + r] * y + cols[2 * 4 + r] * z + cols[3 * 4 + r] * w;
            return out;
        };

        // Offscreen RTs use GL bottom-up layout (flip_vert_y_msl = true): clip +Y -> v=1.0, clip -Y -> v=0.0.
        const auto pos_y = mul_clip(0.0f, 1.0f, 0.0f, 1.0f);
        const auto neg_y = mul_clip(0.0f, -1.0f, 0.0f, 1.0f);
        return std::abs(pos_y[0] - 0.5f) < 1e-5f && std::abs(pos_y[1] - 1.0f) < 1e-5f &&
               std::abs(pos_y[3] - 1.0f) < 1e-5f && std::abs(neg_y[0] - 0.5f) < 1e-5f &&
               std::abs(neg_y[1] - 0.0f) < 1e-5f && std::abs(neg_y[3] - 1.0f) < 1e-5f;
    };

    std::array<float, 4> pdp{};
    std::memcpy(pdp.data(), backend->Constants().ps_data(), sizeof(pdp));
    const bool pdp_ok = (pdp[0] > 0.0f && pdp[1] > 0.0f && pdp[2] > 0.0f && pdp[3] > 0.0f);

    return verify_matrix_at(0) && verify_matrix_at(64) && pdp_ok;
}

bool VerifyResetCtableInvalidationAndMultiContextState()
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

    // 1. Regression for resolution-switch SIGSEGV: bind heap R_constant_table with "screen_res",
    //    invalidate (as CRender::reset_begin() now does before Evict()), free it, then refresh_screen_res().
    {
        auto backend = std::make_unique<CBackend>();
        backend->context_id = 0;
        backend->curr_rt_width = 1280;
        backend->curr_rt_height = 800;

        auto* raw_ct = xr_new<R_constant_table>();
        {
            ref_constant sr = xr_new<R_constant>();
            sr->name = "screen_res";
            sr->destination = RC_dest_vertex;
            sr->type = RC_float;
            sr->vs.cls = RC_1x4;
            sr->vs.location = 0;
            sr->handler = GetScreenResConstantSetup();
            raw_ct->table.push_back(sr);
        }
        backend->set_Constants(raw_ct);
        backend->Invalidate();
        xr_delete(raw_ct); // simulates Resources->Evict() freeing zero-ref ctable

        backend->curr_rt_width = 2560;
        backend->curr_rt_height = 1600;
        backend->refresh_screen_res(); // must safely see ctable == nullptr (zero UAF)
    }

    // 2. Regression for shadow-map depth-test corruption: SdlGpuState::Apply(cmd_list) must target
    //    the calling CBackend (context_id = 1) and never mutate RCache / context_id = 0.
    {
        auto ctx0 = std::make_unique<CBackend>();
        auto ctx1 = std::make_unique<CBackend>();
        ctx0->context_id = 0;
        ctx1->context_id = 1;
        ctx0->Invalidate();
        ctx1->Invalidate();

        // Set distinctive state on ctx0.
        ctx0->set_ZFunc(D3DCMP_NEVER);
        ctx0->set_Z(FALSE);
        ctx0->set_CullMode(D3DCULL_NONE);
        ctx0->set_Stencil(TRUE, D3DCMP_EQUAL, 5, 0xff, 0xff, D3DSTENCILOP_KEEP, D3DSTENCILOP_KEEP, D3DSTENCILOP_KEEP);
        HW.MutableState(0).z_write = FALSE;

        SdlGpuState* st = SdlGpuState::Create();
        st->UpdateRenderState(D3DRS_ZENABLE, TRUE);
        st->UpdateRenderState(D3DRS_ZWRITEENABLE, TRUE);
        st->UpdateRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
        st->UpdateRenderState(D3DRS_CULLMODE, D3DCULL_CCW);
        st->UpdateRenderState(D3DRS_STENCILENABLE, FALSE);
        st->Apply(*ctx1);

        const bool ctx1_ok = (ctx1->get_ZFunc() == D3DCMP_LESSEQUAL) && (ctx1->get_CullMode() == D3DCULL_CCW) &&
                             (HW.ActiveState(1).z_write == TRUE);
        const bool ctx0_untouched = (ctx0->get_ZFunc() == D3DCMP_NEVER) && (ctx0->get_CullMode() == D3DCULL_NONE) &&
                                    (HW.ActiveState(0).z_write == FALSE);
        const bool sentinel_safe = (SdlGpuStateUtils::ConvertCmpFunction(u32(-1)) == SDL_GPU_COMPAREOP_LESS_OR_EQUAL);

        st->Release();
        HW.MutableState(0).Reset();
        HW.MutableState(1).Reset();
        if (!ctx1_ok || !ctx0_untouched || !sentinel_safe)
            return false;
    }

    return true;
}

void ComputeOrthoOffCenterLHForTest(Fmatrix& out, float l, float r, float b, float t, float zn, float zf)
{
    XRMatrixOrthoOffCenterLH(&out, l, r, b, t, zn, zf);
}

bool StepRainDropForTest(RainState& owner, RainState::Item& one, const Fvector& vEye, const Fplane& src_plane,
                         u32 dwTimeGlobal, float dt, float source_radius, float source_offset, float max_distance)
{
    return StepRainDrop(owner, one, vEye, src_plane, dwTimeGlobal, dt, source_radius, source_offset, max_distance);
}
} // namespace xray::render::RENDER_NAMESPACE
