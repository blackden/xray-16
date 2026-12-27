#pragma once

// #define RBackend_PGO

#ifdef RBackend_PGO
#define PGO(a) a
#else
#define PGO(a)
#endif

#include "shared/BufferUtils.h"
#include "R_DStreams.h"
#include "r_constants_cache.h"
#include "R_Backend_xform.h"
#include "R_Backend_hemi.h"
#include "R_Backend_tree.h"

#include "FVF.h"

namespace xray::render::RENDER_NAMESPACE
{
const u32 CULL_CCW = D3DCULL_CCW;
const u32 CULL_CW = D3DCULL_CW;
const u32 CULL_NONE = D3DCULL_NONE;

///		detailed statistic
struct R_statistics_element
{
    u32 verts, dips;
    ICF void add(u32 _verts)
    {
        verts += _verts;
        dips++;
    }
};

struct R_statistics
{
    R_statistics_element s_static;
    R_statistics_element s_flora;
    R_statistics_element s_flora_lods;
    R_statistics_element s_details;
    R_statistics_element s_ui;
    R_statistics_element s_dynamic;
    R_statistics_element s_dynamic_sw;
    R_statistics_element s_dynamic_inst;
    R_statistics_element s_dynamic_1B;
    R_statistics_element s_dynamic_2B;
    R_statistics_element s_dynamic_3B;
    R_statistics_element s_dynamic_4B;
};

#pragma warning(push)
#pragma warning(disable : 4324)
class CBackend
{
public:
    enum
    {
        MaxCBuffers = 14
    };

public:
    R_xforms xforms;
    R_hemi hemi;
    R_tree tree;

private:
    // Render-targets
#if defined(USE_OGL)
    GLuint pFB;
    GLuint pRT[4];
    GLuint pZB;
#elif defined(USE_SDL_GPU)
    SDL_GPUTexture* pRT[4];
    SDL_GPUTexture* pZB;
#else
#error No graphics API selected or enabled!
#endif

    // Vertices/Indices/etc
    SDeclaration* decl;
    VertexBufferHandle vb;
    IndexBufferHandle ib;
    u32 vb_stride;

    // Pixel/Vertex constants
    alignas(16) R_constants constants;
    R_constant_table* ctable;

    // Shaders/State
    ID3DState* state;
#if defined(USE_OGL)
    GLuint ps;
    GLuint vs;
    GLuint gs;
    GLuint pp;
#elif defined(USE_SDL_GPU)
    SDL_GPUShader* ps;
    SDL_GPUShader* vs;
    SDL_GPUShader* gs;
#else
#error No graphics API selected or enabled!
#endif

#ifdef DEBUG
    LPCSTR ps_name;
    LPCSTR vs_name;
    LPCSTR gs_name;
#ifdef USE_OGL
    pcstr pp_name;
#endif
#endif // DEBUG

    u32 stencil_enable;
    u32 stencil_func;
    u32 stencil_ref;
    u32 stencil_mask;
    u32 stencil_writemask;
    u32 stencil_fail;
    u32 stencil_pass;
    u32 stencil_zfail;
    u32 colorwrite_mask;
    u32 fill_mode;
    u32 cull_mode;
    u32 cull_mode_override{CULL_NONE};
    bool cull_mode_override_enabled{false};
    u32 z_enable;
    u32 z_func;
    u32 alpha_ref;

    // Lists
    STextureList* T;
    SMatrixList* M;
    SConstantList* C;

    // Lists-expanded
    CTexture* textures_ps[CTexture::mtMaxPixelShaderTextures]; // stages
    // CTexture* textures_vs[5]; // dmap + 4 vs
    CTexture* textures_vs[CTexture::mtMaxVertexShaderTextures];   // 4 vs
    CTexture* textures_gs[CTexture::mtMaxGeometryShaderTextures]; // 4 vs

    CMatrix* matrices[8]{}; // matrices are supported only for FFP

public:
    struct _stats
    {
        struct
        {
            u32 calls;
            u32 verts;
            u32 polys;
        } render;
        struct
        {
            u32 calls;
            u32 groups_x;
            u32 groups_y;
            u32 groups_z;
        } compute;
        u32 vs;
        u32 ps;
        u32 gs;
        u32 hs;
        u32 ds;
        u32 cs;
        u32 pp;
        u32 decl;
        u32 vb;
        u32 ib;
        u32 states;    // Number of times the shader-state changes
        u32 textures;  // Number of times the shader-tex changes
        u32 matrices;  // Number of times the shader-xform changes
        u32 constants; // Number of times the shader-consts changes
        u32 xforms;
        u32 target_rt;
        u32 target_zb;

        R_statistics r;
    } stat;

    u32 context_id{CHW::IMM_CTX_ID};

public:
    CTexture* get_ActiveTexture(u32 stage)
    {
        if (stage < CTexture::rstVertex)
            return textures_ps[stage];

        if (stage < CTexture::rstGeometry)
            return textures_vs[stage - CTexture::rstVertex];
        VERIFY(!"Invalid texture stage");
        return nullptr;
    }

    float o_hemi;
    float o_hemi_cube[/*CROS_impl::NUM_FACES*/ 6];
    float o_sun;

    void apply_lmaterial();

    void Invalidate();

    // API
    IC void set_xform(u32 ID, const Fmatrix& M);
    IC void set_xform_world(const Fmatrix& M);
    IC void set_xform_view(const Fmatrix& M);
    IC void set_xform_project(const Fmatrix& M);
    IC const Fmatrix& get_xform_world();
    IC const Fmatrix& get_xform_view();
    IC const Fmatrix& get_xform_project();

    u32 curr_rt_width{};
    u32 curr_rt_height{};
    u32 last_const_rt_w{};
    u32 last_const_rt_h{};

    IC void set_pass_targets(const ref_rt& mrt0, const ref_rt& mrt1, const ref_rt& mrt2, const ref_rt& zb);
#if defined(USE_SDL_GPU)
    IC void refresh_screen_res();
    [[nodiscard]] const R_constants& Constants() const noexcept { return constants; }
    [[nodiscard]] R_constants& MutableConstants() noexcept { return constants; }
#endif

#if defined(USE_OGL)
    IC void set_FB(GLuint FB = 0);
    IC void set_RT(GLuint RT, u32 ID = 0);
    IC void set_ZB(GLuint ZB);
    IC GLuint get_FB();
    IC GLuint get_RT(u32 ID = 0);
    IC GLuint get_ZB();
#elif defined(USE_SDL_GPU)
    IC void set_RT(SDL_GPUTexture* RT, u32 ID = 0);
    IC void set_ZB(SDL_GPUTexture* ZB);
    IC SDL_GPUTexture* get_RT(u32 ID = 0);
    IC SDL_GPUTexture* get_ZB();
#else
#error No graphics API selected or enabled!
#endif

#if defined(USE_OGL)
    IC void ClearRT(GLuint rt, const Fcolor& color);

    IC void ClearZB(GLuint zb, float depth);
    IC void ClearZB(GLuint zb, float depth, u8 stencil);

    IC bool ClearRTRect(GLuint rt, const Fcolor& color, size_t numRects, const Irect* rects);
    IC bool ClearZBRect(GLuint zb, float depth, size_t numRects, const Irect* rects);
#elif defined(USE_SDL_GPU)
    IC void ClearRT(SDL_GPUTexture* rt, const Fcolor& color);

    IC void ClearZB(SDL_GPUTexture* zb, float depth);
    IC void ClearZB(SDL_GPUTexture* zb, float depth, u8 stencil);

    IC bool ClearRTRect(SDL_GPUTexture* rt, const Fcolor& color, size_t numRects, const Irect* rects);
    IC bool ClearZBRect(SDL_GPUTexture* zb, float depth, size_t numRects, const Irect* rects);
#else
#error No graphics API selected or enabled!
#endif

    ICF void ClearRT(ref_rt& rt, const Fcolor& color) { ClearRT(rt->pRT, color); }
    ICF bool ClearRTRect(ref_rt& rt, const Fcolor& color, size_t numRects, const Irect* rects)
    {
        return ClearRTRect(rt->pRT, color, numRects, rects);
    }

#if defined(USE_OGL)
    ICF void ClearZB(ref_rt& zb, float depth) { ClearZB(zb->pRT, depth); }
    ICF void ClearZB(ref_rt& zb, float depth, u8 stencil) { ClearZB(zb->pRT, depth, stencil); }
    ICF bool ClearZBRect(ref_rt& zb, float depth, size_t numRects, const Irect* rects)
    {
        return ClearZBRect(zb->pRT, depth, numRects, rects);
    }
#elif defined(USE_SDL_GPU)
    ICF void ClearZB(ref_rt& zb, float depth) { ClearZB(zb->pZRT, depth); }
    ICF void ClearZB(ref_rt& zb, float depth, u8 stencil) { ClearZB(zb->pZRT, depth, stencil); }
    ICF bool ClearZBRect(ref_rt& zb, float depth, size_t numRects, const Irect* rects)
    {
        return ClearZBRect(zb->pZRT, depth, numRects, rects);
    }
#else
#error No graphics API selected or enabled!
#endif

    IC void set_Constants(R_constant_table* C);
    void set_Constants(ref_ctable& C) { set_Constants(C._get()); }

    void set_Textures(STextureList* T);
    void set_Textures(ref_texture_list& T) { set_Textures(T._get()); }

    IC void set_Matrices(SMatrixList* M);
    IC void set_Matrices(ref_matrix_list& M) { set_Matrices(M._get()); }

    IC void set_Pass(SPass* P);
    void set_Pass(ref_pass& P) { set_Pass(P._get()); }

    ICF void set_Element(ShaderElement* S, u32 pass = 0);
    void set_Element(ref_selement& S, u32 pass = 0) { set_Element(S._get(), pass); }

    ICF void set_Shader(Shader* S, u32 pass = 0);
    void set_Shader(ref_shader& S, u32 pass = 0) { set_Shader(S._get(), pass); }

    ICF void set_States(SState* _state);
    ICF void set_States(ref_state& _state) { set_States(_state._get()); }

    ICF void set_Format(SDeclaration* _decl);

private:
#if defined(USE_OGL)
    ICF void set_PS(GLuint _ps, LPCSTR _n = 0);
#elif defined(USE_SDL_GPU)
    ICF void set_PS(SDL_GPUShader* _ps, LPCSTR _n = 0);
#else
#error No graphics API selected or enabled!
#endif

    ICF void set_PS(ref_ps& _ps) { set_PS(_ps->sh, _ps->cName.c_str()); }

    ICF void set_GS(ref_gs& _gs) { set_GS(_gs->sh, _gs->cName.c_str()); }

#if defined(USE_OGL)
    ICF void set_GS(GLuint _gs, LPCSTR _n = 0);

    ICF void set_PP(GLuint _pp, pcstr _n = nullptr);
    ICF void set_PP(ref_pp& _pp) { set_PP(_pp->pp, _pp->cName.c_str()); }
#elif defined(USE_SDL_GPU)
    ICF void set_GS(SDL_GPUShader* _gs, LPCSTR _n = 0);
#endif

    ICF void set_VS(ref_vs& _vs);

#if defined(USE_OGL)
    ICF void set_VS(GLuint _vs, LPCSTR _n = 0);
#elif defined(USE_SDL_GPU)
    ICF void set_VS(SDL_GPUShader* _vs, LPCSTR _n = 0);
#else
#error No graphics API selected or enabled!
#endif

public:
public:
#if defined(USE_OGL) || defined(USE_SDL_GPU)
    ICF bool is_TessEnabled() { return false; }
#else
#error No graphics API selected or enabled!
#endif

    ICF void set_Vertices(VertexBufferHandle _vb, u32 _vb_stride);
#ifdef USE_OGL
    ICF void SetBaseVertex(u32 baseV);
    ICF void DrawIndexedBaseVertex(GLenum topology, u32 indexCount, u32 startI, u32 baseV);
#endif
    ICF void set_Indices(IndexBufferHandle _ib);
    ICF void set_Geometry(SGeometry* _geom);
    ICF void set_Geometry(ref_geom& _geom) { set_Geometry(_geom._get()); }
    IC void set_Stencil(u32 _enable, u32 _func = D3DCMP_ALWAYS, u32 _ref = 0x00, u32 _mask = 0x00,
                        u32 _writemask = 0x00, u32 _fail = D3DSTENCILOP_KEEP, u32 _pass = D3DSTENCILOP_KEEP,
                        u32 _zfail = D3DSTENCILOP_KEEP);
    IC void set_Z(u32 _enable);
    IC void set_ZFunc(u32 _func);
    IC void set_AlphaRef(u32 _value);
    IC void set_ColorWriteEnable(u32 _mask = D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN |
                                             D3DCOLORWRITEENABLE_BLUE | D3DCOLORWRITEENABLE_ALPHA);
    IC void set_CullMode(u32 _mode);
    IC void set_CullModeOverride(bool enable, u32 mode = CULL_NONE);
    u32 get_CullMode() const noexcept { return cull_mode_override_enabled ? cull_mode_override : cull_mode; }
    u32 get_ZFunc() const noexcept { return z_func; }
    IC void set_FillMode(u32 _mode);
    void set_ClipPlanes(u32 _enable, Fplane* _planes = nullptr, u32 count = 0);
    void set_ClipPlanes(u32 _enable, Fmatrix* _xform = nullptr, u32 fmask = 0xff);
    IC void set_Scissor(const Irect* rect = nullptr);
    IC void SetViewport(const D3D_VIEWPORT& viewport) const;

    IC void SetTextureFactor(u32 factor) const;
    IC void SetAmbient(u32 ambient) const;

    // constants
    ICF ref_constant get_c(LPCSTR n)
    {
        if (ctable)
            return ctable->get(n);
        return nullptr;
    }

    ICF ref_constant get_c(const shared_str& n)
    {
        if (ctable)
            return ctable->get(n);
        return nullptr;
    }

    // constants - direct (fast)
    template <typename... Args> ICF void set_c(R_constant* C, Args&&... args)
    {
        if (!C)
            return;
#ifdef USE_OGL
        if (!GLAD_GL_ARB_separate_shader_objects)
            VERIFY(C->pp.program == pp);
#endif
        constants.set(C, std::forward<Args>(args)...);
    }

    template <typename... Args> ICF void set_ca(R_constant* C, Args&&... args)
    {
        if (!C)
            return;
#ifdef USE_OGL
        if (!GLAD_GL_ARB_separate_shader_objects)
            VERIFY(C->pp.program == pp);
#endif
        constants.seta(C, std::forward<Args>(args)...);
    }

    // constants - raw string (slow)
    template <typename... Args> ICF void set_c(cpcstr name, Args&&... args)
    {
        if (!ctable)
            return;
        set_c(ctable->get(name)._get(), std::forward<Args>(args)...);
    }

    template <typename... Args> ICF void set_ca(cpcstr name, Args&&... args)
    {
        if (!ctable)
            return;
        set_ca(ctable->get(name)._get(), std::forward<Args>(args)...);
    }

    // constants - shared_str (average)
    template <typename... Args> ICF void set_c(const shared_str& name, Args&&... args)
    {
        if (!ctable)
            return;
        set_c(ctable->get(name)._get(), std::forward<Args>(args)...);
    }

    template <typename... Args> ICF void set_ca(const shared_str& name, Args&&... args)
    {
        if (!ctable)
            return;
        set_ca(ctable->get(name)._get(), std::forward<Args>(args)...);
    }

    // Rendering
    ICF void Render(D3DPRIMITIVETYPE T, u32 baseV, u32 startV, u32 countV, u32 startI, u32 PC);
    ICF void Render(D3DPRIMITIVETYPE T, u32 startV, u32 PC);

    ICF void submit() {}

    void gpu_mark_begin(const wchar_t* name);
    void gpu_mark_end();

    // Device create / destroy / frame signaling
    void OnFrameBegin();
    void OnFrameEnd();
    void OnDeviceCreate();
    void OnDeviceDestroy();
    void SetupStates();

    // Debug render
    void dbg_DP(D3DPRIMITIVETYPE pt, ref_geom geom, u32 vBase, u32 pc);
    void dbg_DIP(D3DPRIMITIVETYPE pt, ref_geom geom, u32 baseV, u32 startV, u32 countV, u32 startI, u32 PC);
    void dbg_SetRS(D3DRENDERSTATETYPE p1, u32 p2);
    void dbg_SetSS(u32 sampler, D3DSAMPLERSTATETYPE type, u32 value);
#ifdef DEBUG
    void dbg_Draw(D3DPRIMITIVETYPE T, FVF::L* pVerts, u32 vcnt, u16* pIdx, int pcnt);
    void dbg_Draw(D3DPRIMITIVETYPE T, FVF::L* pVerts, int pcnt);

    void dbg_DrawAABB(Fvector& T, float sx, float sy, float sz, u32 C)
    {
        Fvector half_dim;
        half_dim.set(sx, sy, sz);
        Fmatrix TM;
        TM.translate(T);
        dbg_DrawOBB(TM, half_dim, C);
    }

    void dbg_DrawOBB(Fmatrix& T, Fvector& half_dim, u32 C);
    void dbg_DrawTRI(Fmatrix& T, Fvector* p, u32 C) { dbg_DrawTRI(T, p[0], p[1], p[2], C); }
    void dbg_DrawTRI(Fmatrix& T, Fvector& p1, Fvector& p2, Fvector& p3, u32 C);
    void dbg_DrawLINE(Fmatrix& T, Fvector& p1, Fvector& p2, u32 C);
    void dbg_DrawEllipse(Fmatrix& T, u32 C);
#endif
    void dbg_OverdrawBegin();
    void dbg_OverdrawEnd();

    CBackend() : xforms(*this), tree(*this), hemi(*this) { Invalidate(); }

private:
    // Debug Draw
    void InitializeDebugDraw();
    void DestroyDebugDraw();

    ref_geom vs_L;
    ref_geom vs_TL;
};
#pragma warning(pop)

#define RCache RImplementation.get_imm_context().cmd_list
} // namespace xray::render::RENDER_NAMESPACE
