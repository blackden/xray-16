#pragma once

#include "shared/D3DXRenderBase.h"
#include "shared/r__occlusion.h"
#include "shared/r__sync_point.h"

#include "shared/PSLibrary.h"

#include "r2_types.h"

#include "shared/HOM.h"
#include "shared/DetailManager.h"
#include "shared/ModelPool.h"
#include "shared/WallmarksEngine.h"

#include "render/frontend/SMAP_Allocator.h"
#include "shared/Light_DB.h"
#include "shared/Light_Render_Direct.h"
#include "shared/LightTrack.h"
#include "shared/r_sun_cascades.h"

#include "Include/xrRender/IRenderable.h"
#include "xrCore/Threading/TaskManager.hpp"
#include "xrCore/FMesh.hpp"

namespace xray::render::RENDER_NAMESPACE
{
class CRenderTarget;
class dxRender_Visual;

// TODO: move it into separate file.
struct i_render_phase
{
    explicit i_render_phase(const xr_string& name_in) : name(name_in)
    {
        o.active = false;
        o.mt_calc_enabled = false;
        o.mt_draw_enabled = false;
    }

    virtual ~i_render_phase() = default;

    ICF void run()
    {
        if (!o.active)
            return;

        main_task = &TaskScheduler->CreateTask(
            [this]
            {
                calculate();

                if (o.mt_draw_enabled)
                {
                    draw_task = &TaskScheduler->AddTask(*main_task, [this] { render(); });
                }
            });

        if (o.mt_calc_enabled)
        {
            TaskScheduler->PushTask(*main_task);
        }
        else
        {
            TaskScheduler->RunTask(*main_task);
        }
    }

    ICF void sync()
    {
        if (main_task && TaskScheduler)
            TaskScheduler->Wait(*main_task);
        main_task = nullptr;

        if (o.mt_draw_enabled && draw_task)
        {
            // draw task should be finished as sub task of main
            VERIFY(draw_task->IsFinished());
            draw_task = nullptr;
        }
        else
        {
            render();
        }

        flush();

        o.active = false;
    }

    ICF void wait_teardown()
    {
        if (main_task && TaskScheduler)
            TaskScheduler->Wait(*main_task);
        main_task = nullptr;
        draw_task = nullptr;
        on_teardown();
        o.active = false;
    }

    virtual void init() = 0;
    virtual void calculate() = 0;
    virtual void render() = 0;
    virtual void flush() {}
    virtual void on_teardown() {}

    struct options_t
    {
        u32 active : 1;
        u32 mt_calc_enabled : 1;
        u32 mt_draw_enabled : 1;
    } o;
    Task* main_task{nullptr};
    Task* draw_task{nullptr};
    xr_string name{"<UNKNOWN>"};
};

struct render_main : public i_render_phase
{
    render_main() : i_render_phase("main_render") {}

    void init() override;
    void calculate() override;
    void render() override;
};

struct render_rain : public i_render_phase
{
    render_rain() : i_render_phase("rain_render") {}

    void init() override;
    void calculate() override;
    void render() override;
    void flush() override;
    void on_teardown() override
    {
        context_id = R_dsgraph_structure::INVALID_CONTEXT_ID;
        rain_factor = 0.0f;
        m_has_valid_smap = false;
    }

    // render_rain lives in the global RImplementation, but a light reaches the game session in its
    // constructor (RHost().SpatialSpace()) and the renderer in its destructor. RainLight is
    // created on the first rendered frame (init(), idempotent OnDeviceCreate()) and destroyed by
    // CRender::destroy(): never before main(), before g_pGamePersistent, or after the host unbinds.
    void OnDeviceCreate();
    void OnDeviceDestroy();
    [[nodiscard]] bool evaluate_activation(bool wet_surf_enabled, float density, bool camera_moved, float wet_far,
                                           int rain_smapsize) noexcept;

    light* RainLight{nullptr};
    u32 context_id{R_dsgraph_structure::INVALID_CONTEXT_ID};
    float rain_factor{0.0f};
    bool m_has_valid_smap{false};
    float m_saved_wet_far{0.0f};
    int m_saved_rain_smapsize{0};
};

struct render_sun : public i_render_phase
{
    render_sun() : i_render_phase("sun_render") {}

    void init() override;
    void calculate() override;
    void render() override;
    void flush() override;
    void on_teardown() override
    {
        for (u32& id : contexts_ids)
            id = R_dsgraph_structure::INVALID_CONTEXT_ID;
    }

    void accumulate_cascade(u32 cascade_ind);

    sun::cascade m_sun_cascades[R__NUM_SUN_CASCADES];
    light* sun{nullptr};
    bool need_to_render_sunshafts{false};
    bool last_cascade_chain_mode{false};

    u32 contexts_ids[R__NUM_SUN_CASCADES]{};
};

struct render_sun_old : public i_render_phase
{
    render_sun_old() : i_render_phase("sun_render_old") {}

    void init() override;
    void calculate() override {}
    void render() override;
    void flush() override;
    void on_teardown() override { context_id = R_dsgraph_structure::INVALID_CONTEXT_ID; }

    void render_sun();
    void render_sun_near();
    void render_sun_filtered() const;

    xr_vector<sun::cascade> m_sun_cascades;
    xr_vector<Fbox> s_casters;
    light* sun{nullptr};
    u32 context_id{R_dsgraph_structure::INVALID_CONTEXT_ID};
};
//----

// definition
class CRender final : public D3DXRenderBase
{
public:
    enum
    {
        PHASE_NORMAL = 0, // E[0]
        PHASE_SMAP = 1,   // E[1]
    };

    enum
    {
        MSAA_ATEST_NONE = 0x0,        //	Hi bit - DX10.1 mode
        MSAA_ATEST_DX10_0_ATOC = 0x1, //	Lo bit - ATOC mode
        MSAA_ATEST_DX10_1_NATIVE = 0x2,
        MSAA_ATEST_DX10_1_ATOC = 0x3,
    };

    enum
    {
        MMSM_OFF = 0,
        MMSM_ON,
        MMSM_AUTO,
        MMSM_AUTODETECT
    };

public:
    struct _options
    {
        u32 bug : 1;

        u32 ssao_blur_on : 1;
        u32 ssao_opt_data : 1;
        u32 ssao_half_data : 1;
        u32 ssao_hbao : 1;
        u32 ssao_hdao : 1;
        u32 ssao_ultra : 1;
        u32 hbao_vectorized : 1;

        u32 rain_smapsize : 16;
        u32 smapsize : 16;
        u32 depth16 : 1;
        u32 mrt : 1;
        u32 mrtmixdepth : 1;
        u32 fp16_filter : 1;
        u32 fp16_blend : 1;
        u32 albedo_wo : 1; // work-around albedo on less capable HW
        u32 HW_smap : 1;
        u32 HW_smap_PCF : 1;
        u32 HW_smap_FETCH4 : 1;

        u32 HW_smap_FORMAT : 32;

        u32 nvstencil : 1;
        u32 nvdbt : 1;

        u32 nullrt : 1;
        u32 ffp : 1; // don't use shaders, only fixed-function pipeline or software processing

        u32 distortion_enabled : 1;
        u32 mblur : 1;

        u32 sunfilter : 1;
        u32 sunstatic : 1;
        u32 sjitter : 1;
        u32 noshadows : 1;
        u32 Tshadows : 1; // transluent shadows
        u32 oldshadowcascades : 1;
        u32 disasm : 1;
        u32 advancedpp : 1; //	advanced post process (DOF, SSAO, volumetrics, etc.)
        u32 volumetricfog : 1;

        u32 msaa : 1;        // DX10.0 path
        u32 msaa_hybrid : 1; // DX10.0 main path with DX10.1 A-test msaa allowed
        u32 msaa_opt : 1;    // DX10.1 path
        u32 gbuffer_opt : 1;
        u32 dx11_sm4_1 : 1;     // DX10.1 path
        u32 msaa_alphatest : 2; //	A-test mode
        u32 msaa_samples : 4;

        u32 minmax_sm : 2;
        u32 minmax_sm_screenarea_threshold;

        u32 tessellation : 1;

        u32 forcegloss : 1;
        u32 forceskinw : 1;

        u32 support_rt_arrays : 1;

        // Per-frame mutable flags kept outside read-only capability bitfields to avoid TSan tearing.
        bool distortion{};
        bool mt_calculate{};
        bool mt_render{};

        float forcegloss_v{0.f};
    } o{};

    struct RenderR2Statistics
    {
        u32 l_total;
        u32 l_visible;
        u32 l_shadowed;
        u32 l_unshadowed;
        s32 s_used;
        s32 s_merged;
        s32 s_finalclip;
        u32 ic_total;
        u32 ic_culled;

        RenderR2Statistics() { FrameStart(); }
        void FrameStart()
        {
            l_total = 0;
            l_visible = 0;
            l_shadowed = 0;
            l_unshadowed = 0;
            s_used = 0;
            s_merged = 0;
            s_finalclip = 0;
            ic_total = 0;
            ic_culled = 0;
        }

        void FrameEnd() {}
    };

public:
    RenderR2Statistics Stats;
    // Sector detection and visibility
    IRender_Sector::sector_id_t last_sector_id{IRender_Sector::INVALID_SECTOR_ID};
    u32 uLastLTRACK{0};
    xrXRC Sectors_xrc;
    CDB::MODEL* rmPortals{nullptr};
    CHOM HOM;
    Task* ProcessHOMTask{nullptr};
    R_occlusion HWOCC;

    // Global vertex-buffer container
    xr_vector<FSlideWindowItem> SWIs;
    xr_vector<ref_shader> Shaders;
    typedef svector<VertexElement, MAXD3DDECLLENGTH + 1> VertexDeclarator;
    xr_vector<VertexDeclarator> nDC, xDC;
    xr_vector<VertexStagingBuffer> nVB, xVB;
    xr_vector<IndexStagingBuffer> nIB, xIB;
    xr_vector<dxRender_Visual*> Visuals;
    CPSLibrary PSLibrary;

    CDetailManager* Details{nullptr};
    CModelPool* Models{nullptr};
    CWallmarksEngine* Wallmarks{nullptr};

    CRenderTarget* Target{nullptr}; // Render-target

    CLight_DB Lights;
    CLight_Compute_XFORM_and_VIS LR;
    xr_vector<light*> Lights_LastFrame;
    SMAP_Allocator LP_smap_pool;
    light_Package LP_normal;
    light_Package LP_pending;

    xr_vector<Fbox3> main_coarse_structure;

    R_sync_point q_sync_point;

    bool m_bFirstFrameAfterReset{}; // Determines weather the frame is the first after resetting device.

    bool m_fast_geom_loaded{};

private:
    // Loading / Unloading
    void LoadBuffers(CStreamReader* fs, bool alternative);
    void LoadVisuals(IReader* fs);
    void LoadLights(IReader* fs);
    void LoadSectors(IReader* fs);
    void LoadSWIs(CStreamReader* fs);
#if RENDER != R_R2
    void Load3DFluid();
#endif

public:
    void render_forward();
    void render_indirect(light* L) const;
    void render_lights(light_Package& LP);

    render_main r_main;
#if RENDER != R_R2
    render_rain r_rain;
#endif

    render_sun r_sun;
    render_sun_old r_sun_old;

public:
    auto get_largest_sector() const { return largest_sector_id; }
    ShaderElement* rimp_select_sh_static(dxRender_Visual* pVisual, float cdist_sq, u32 phase);
    ShaderElement* rimp_select_sh_dynamic(dxRender_Visual* pVisual, float cdist_sq, u32 phase);
    VertexElement* getVB_Format(int id, bool alternative = false);
    VertexStagingBuffer* getVB(int id, bool alternative = false);
    IndexStagingBuffer* getIB(int id, bool alternative = false);
    FSlideWindowItem* getSWI(int id);
    IRenderVisual* model_CreatePE(LPCSTR name);

    // HW-occlusion culling
    u32 occq_begin(u32& ID) { return HWOCC.occq_begin(ID); }
    void occq_end(u32& ID) { HWOCC.occq_end(ID); }
    auto occq_get(u32& ID) { return HWOCC.occq_get(ID); }

    ICF void apply_object(CBackend& cmd_list, IRenderable* O)
    {
        if (!O || !O->renderable_ROS())
            return;

        CROS_impl& LT = *(CROS_impl*)O->renderable_ROS();
        LT.update_smooth(O);
        cmd_list.o_hemi = 0.75f * LT.get_hemi();
        // o_hemi						= 0.5f*LT.get_hemi			()	;
        cmd_list.o_sun = 0.75f * LT.get_sun();
        CopyMemory(cmd_list.o_hemi_cube, LT.get_hemi_cube(), CROS_impl::NUM_FACES * sizeof(float));
    }

public:
    // feature level
    GenerationLevel GetGeneration() const override { return IRender::GENERATION_R2; }
    bool is_sun_static() override { return o.sunstatic; }

#if defined(USE_OGL)
    BackendAPI GetBackendAPI() const override { return IRender::BackendAPI::OpenGL; }
    u32 get_dx_level() override { return /*HW.pDevice1?0x000A0001:*/ 0x000A0000; }
    pcstr getShaderPath() override { return "gl\\"; }
#elif defined(USE_SDL_GPU)
    BackendAPI GetBackendAPI() const override { return IRender::BackendAPI::OpenGL; }
    u32 get_dx_level() override { return 0x000A0000; }
    pcstr getShaderPath() override { return "gpu\\"; }
#else
#error No graphics API selected or enabled!
#endif

    [[nodiscard]]
    bool IsFastGeomSupported() const
    {
        return m_fast_geom_loaded;
    }

    // Loading / Unloading
    void create() override;
    void destroy() override;
    void reset_begin() override;
    void reset_end() override;

    void level_Load(IReader*) override;
    void level_Unload() override;
    void FlushPendingIO() override;
    void level_SetNextName(pcstr level_name) override;
    void level_ClearRetainedCache() override;
    void SetMemoryBudgetBytes(size_t bytes) override;
    [[nodiscard]] bool level_IsNextLevelSame() const override;

#if defined(USE_OGL)
    GLuint texture_load(pcstr fname, u32& msize, GLenum& ret_desc, u32& ret_width, u32& ret_height);
#elif defined(USE_SDL_GPU)
    SDL_GPUTexture* texture_load(pcstr fname, u32& msize, SDL_GPUTextureType& ret_desc, u32& ret_width,
                                 u32& ret_height);
#else
#error No graphics API selected or enabled!
#endif

    HRESULT shader_compile(pcstr name, IReader* fs, pcstr pFunctionName, pcstr pTarget, u32 Flags,
                           void*& result) override;

    // Information
    void DumpStatistics(class IGameFont& font, class IPerformanceAlert* alert) override;
    ref_shader getShader(int id);
    IRenderVisual* getVisual(int id) override;

    // Main
    void add_Visual(u32 context_id, IRenderable* root, IRenderVisual* V,
                    Fmatrix& m) override; // add visual leaf	(no culling performed at all)
    // wallmarks
    void add_StaticWallmark(ref_shader& S, const Fvector& P, float s, CDB::TRI* T, Fvector* V);
    void add_StaticWallmark(IWallMarkArray* pArray, const Fvector& P, float s, CDB::TRI* T, Fvector* V) override;
    void add_StaticWallmark(const wm_shader& S, const Fvector& P, float s, CDB::TRI* T, Fvector* V) override;
    void clear_static_wallmarks() override;
    void add_SkeletonWallmark(intrusive_ptr<CSkeletonWallmark> wm);
    void add_SkeletonWallmark(const Fmatrix* xf, CKinematics* obj, ref_shader& sh, const Fvector& start,
                              const Fvector& dir, float size);
    void add_SkeletonWallmark(const Fmatrix* xf, IKinematics* obj, IWallMarkArray* pArray, const Fvector& start,
                              const Fvector& dir, float size) override;

    //
    IBlender* blender_create(CLASS_ID cls);
    void blender_destroy(IBlender*&);

    //
    IRender_ObjectSpecific* ros_create(IRenderable* parent) override;
    void ros_destroy(IRender_ObjectSpecific*&) override;

    // Lighting
    IRender_Light* light_create() override;
    IRender_Glow* glow_create() override;

    // Models
    IRenderVisual* model_CreateParticles(LPCSTR name) override;
    IRender_DetailModel* model_CreateDM(IReader* F);
    IRenderVisual* model_Create(LPCSTR name, IReader* data = nullptr) override;
    IRenderVisual* model_CreateChild(LPCSTR name, IReader* data) override;
    IRenderVisual* model_Duplicate(IRenderVisual* V) override;
    void model_Delete(IRenderVisual*& V, bool bDiscard) override;
    void model_Delete(IRender_DetailModel*& F);
    void model_Logging(bool bEnable) override { Models->Logging(bEnable); }
    void models_Prefetch() override;
    void models_Clear(bool b_complete) override;

    // Occlusion culling
    bool occ_visible(vis_data& V) override;
    bool occ_visible(Fbox& B) override;
    bool occ_visible(sPoly& P) override;

    // Main
    void OnCameraUpdated() override;

    void Calculate() override;
    void Render() override;
    void RenderMenu() override;

    void Screenshot(ScreenshotMode mode = SM_NORMAL, pcstr name = nullptr) override;
    void OnFrame() override;

    void BeforeWorldRender() override; //--#SM+#-- +SecondVP+ Procedure is called before world render and post-effects
    void AfterWorldRender() override;  //--#SM+#-- +SecondVP+ Procedure is called after world render and before UI

    void SetPostProcessParams(const SPPInfo& ppi) override;

#if defined(USE_OGL) || defined(USE_SDL_GPU)
    RenderContext GetCurrentContext() const override;
    void MakeContextCurrent(RenderContext context) override;
#endif

    // Render mode
    void rmNear(CBackend& cmd_list);
    void rmFar(CBackend& cmd_list);
    void rmNormal(CBackend& cmd_list);

    // Constructor/destructor/loader
    CRender();
    ~CRender() override;

    void addShaderOption(pcstr name, pcstr value);
    void clearAllShaderOptions() { m_ShaderOptions.clear(); }

#if defined(USE_SDL_GPU)
    friend bool VerifyWarmLevelRetention();
#endif

private:
#if defined(USE_OGL) || defined(USE_SDL_GPU)
    xr_string m_ShaderOptions;
#else
#error No graphics API selected or enabled!
#endif

    struct RetainedLevelState
    {
        bool valid{false};
        xr_string level_name;
        u16 level_version{0};
        u16 level_quality{0};
        u32 level_crc{0};

        xr_vector<ref_shader> Shaders;
        xr_vector<FSlideWindowItem> SWIs;
        xr_vector<VertexDeclarator> nDC;
        xr_vector<VertexDeclarator> xDC;
        xr_vector<VertexStagingBuffer> nVB;
        xr_vector<VertexStagingBuffer> xVB;
        xr_vector<IndexStagingBuffer> nIB;
        xr_vector<IndexStagingBuffer> xIB;
        xr_vector<dxRender_Visual*> Visuals;

        bool m_fast_geom_loaded{false};
        CDB::MODEL* rmPortals{nullptr};
        IRender_Sector::sector_id_t largest_sector_id{IRender_Sector::INVALID_SECTOR_ID};
        xr_vector<CSector::level_sector_data_t> sectors_data;
        xr_vector<CPortal::level_portal_data_t> portals_data;

        CDetailManager* Details{nullptr};
        bool hom_retained{false};
        bool lights_retained{false};

        u32 detail_dm_size{0};
        float detail_density{0.f};
        float detail_height{0.f};

        size_t estimated_bytes{0};
    };

    IRender_Sector::sector_id_t largest_sector_id{IRender_Sector::INVALID_SECTOR_ID};
    RetainedLevelState m_retained_level;
    xr_string m_next_level_name;
    xr_string m_loaded_level_name;
    u16 m_loaded_level_version{0};
    u16 m_loaded_level_quality{0};
    u32 m_loaded_level_crc{0};
    xr_vector<CSector::level_sector_data_t> m_loaded_sectors_data;
    xr_vector<CPortal::level_portal_data_t> m_loaded_portals_data;
    size_t m_memory_budget_bytes{0};
};

extern CRender RImplementation;
} // namespace xray::render::RENDER_NAMESPACE
