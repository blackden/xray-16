#pragma once

#include "Include/xrRender/IRender.h"
#include "cdb/ISpatial.h"
#include "r__dsgraph_types.h"
#include "r__dsgraph_structure.h"
#include "r__sector.h"
#include "xr_effgamma.h"

#include <atomic>

namespace xray::render::RENDER_NAMESPACE
{
// Common part of interface implementation for all D3D renderers
class D3DXRenderBase : public IRender
{
public:
    D3DXRenderBase()
    {
#if RENDER != R_R1
        for (int id = 0; id < R__NUM_CONTEXTS; ++id)
            contexts_pool[id].cmd_list.context_id = id;
        contexts_pool[R_dsgraph_structure::IMM_CTX_ID].context_id = R_dsgraph_structure::IMM_CTX_ID;
#else
        context_imm.context_id = R_dsgraph_structure::IMM_CTX_ID;
#endif
    }

    // Per-frame CPU hook (M3.3 #35). Was a `pureFrame` the renderer registered in
    // Device.seqFrame at REG_PRIORITY_HIGH + 0x12345678. Now L3 drives it: CEngine::OnFrame()
    // (seqFrame, REG_PRIORITY_HIGH + 1000, nothing in between) -> IRenderFrontend::TickFrame()
    // -> RenderBackendGL::OnFrame() -> TickFrame() -> OnFrame(), once per frame.
    virtual void OnFrame() = 0;
    void TickFrame()
    {
        if (m_created)
            OnFrame();
    }
    // Between create() and destroy() (scene storage such as Models exists), whichever path
    // created the device: legacy IRender::Create() from L3 or RenderBackendGL::Create().
    [[nodiscard]] bool IsRendererCreated() const noexcept { return m_created; }

protected:
    bool m_created{};

public:
    // friend class CSkeletonX; // Stats.Skinning
    // friend class CKinematics; // Stats.Animation
    RenderStatistics BasicStats;

public:
    //	Gamma correction functions
    virtual void setGamma(float fGamma) override;
    virtual void setBrightness(float fGamma) override;
    virtual void setContrast(float fGamma) override;
    virtual void updateGamma() override;
    // Viewport colour grading consumed by the combine_2 pass (#214).
    CGammaControl& GetGammaControl() { return m_Gamma; }
    const CGammaControl& GetGammaControl() const { return m_Gamma; }

    //	Destroy
    virtual void OnDeviceDestroy(bool bKeepTextures) override;
    virtual void Destroy() override;
    virtual void Reset(SDL_Window* hWnd, u32& dwWidth, u32& dwHeight, float& fWidth_2, float& fHeight_2) override;

    //	Init
    virtual void ObtainRequiredWindowFlags(u32& /*windowFlags*/) override;
    virtual void SetupStates() override;
    virtual void OnDeviceCreate(const char* shName) override;
    virtual void Create(SDL_Window* hWnd, u32& dwWidth, u32& dwHeight, float& fWidth_2, float& fHeight_2) override;

    //	Overdraw
    virtual void overdrawBegin() override;
    virtual void overdrawEnd() override;
    //	Resources control
    virtual void DeferredLoad(bool E) override;
    virtual void ResourcesDeferredUpload() override;
    virtual void ResourcesDeferredUnload() override;
    virtual void ResourcesGetMemoryUsage(u32& m_base, u32& c_base, u32& m_lmaps, u32& c_lmaps) override;
    virtual void ResourcesDestroyNecessaryTextures() override;
    virtual void ResourcesStoreNecessaryTextures() override;
    virtual void ResourcesDumpMemoryUsage() override;
    //	HWSupport
    virtual bool HWSupportsShaderYUV2RGB() override;
    //	Device state
    virtual DeviceState GetDeviceState() override;
    virtual bool GetForceGPU_REF() override;
    virtual u32 GetCacheStatPolys() override;
    virtual void Begin() override;
    virtual void Clear() override;
    virtual void End() override;
    virtual void ClearTarget() override;
    virtual void SetCacheXform(Fmatrix& mView, Fmatrix& mProject) override;
    virtual void OnAssetsChanged() override;
    virtual void DumpStatistics(class IGameFont& font, class IPerformanceAlert* alert) override;

    xrImTextureData GetImGuiTextureId(pcstr texture_name) override;

    RenderContext GetCurrentContext() const override { return IRender::PrimaryContext; }
    void MakeContextCurrent(RenderContext /*context*/) override {}

    [[nodiscard]] xray::render::RenderLoadStats GetLoadStats() const override;
    void ResetLoadStats() override;

    CBackend& get_imm_command_list() { return get_imm_context().cmd_list; }

#if RENDER != R_R1
    ICF u32 alloc_context(bool alloc_cmd_list = true)
    {
        u32 mask = contexts_used_mask.load(std::memory_order_acquire);
        int id = -1;
        for (;;)
        {
            id = -1;
            for (int i = 0; i < R__NUM_PARALLEL_CONTEXTS; ++i) // TODO: ffs intrinsic
            {
                if ((mask & (1u << i)) == 0)
                {
                    id = i;
                    break;
                }
            }
            if (id < 0)
                return R_dsgraph_structure::INVALID_CONTEXT_ID;
            if (contexts_used_mask.compare_exchange_weak(mask, mask | (1u << id), std::memory_order_acq_rel,
                                                         std::memory_order_acquire))
                break;
        }
#if defined(USE_SDL_GPU)
        contexts_pool[id].cmd_list.context_id = id;
        UNUSED(alloc_cmd_list);
#else
        contexts_pool[id].cmd_list.context_id = alloc_cmd_list ? id : CHW::IMM_CTX_ID;
#endif
        contexts_pool[id].reset();
        contexts_pool[id].context_id = id;
        return id;
    }

    ICF R_dsgraph_structure& get_context(u32 id)
    {
        VERIFY(id < R__NUM_CONTEXTS);
        if (id == R_dsgraph_structure::IMM_CTX_ID)
        {
            return get_imm_context();
        }
        VERIFY((contexts_used_mask.load(std::memory_order_acquire) & (1u << id)) != 0);
        VERIFY(contexts_pool[id].context_id == id);
        return contexts_pool[id];
    }

    ICF void release_context(u32 id)
    {
        VERIFY(id != R_dsgraph_structure::IMM_CTX_ID); // never release immediate context
        VERIFY(id < R__NUM_PARALLEL_CONTEXTS);
        VERIFY((contexts_used_mask.load(std::memory_order_acquire) & (1u << id)) != 0);
        VERIFY(contexts_pool[id].context_id != R_dsgraph_structure::INVALID_CONTEXT_ID);
        contexts_used_mask.fetch_and(~(1u << id), std::memory_order_acq_rel);
    }

    ICF R_dsgraph_structure& get_imm_context()
    {
        auto& ctx = contexts_pool[R_dsgraph_structure::IMM_CTX_ID];
        VERIFY(ctx.context_id == R_dsgraph_structure::IMM_CTX_ID);
        VERIFY(ctx.cmd_list.context_id == R_dsgraph_structure::IMM_CTX_ID);
        return ctx;
    }

    ICF void cleanup_contexts()
    {
        for (int id = 0; id < R__NUM_CONTEXTS; ++id)
        {
#if defined(USE_SDL_GPU)
            contexts_pool[id].cmd_list.context_id = id;
#endif
            contexts_pool[id].reset();
        }
        contexts_pool[R_dsgraph_structure::IMM_CTX_ID].context_id = R_dsgraph_structure::IMM_CTX_ID;
        contexts_used_mask.store(1u << R_dsgraph_structure::IMM_CTX_ID, std::memory_order_release);
    }
#else
    ICF R_dsgraph_structure& get_imm_context()
    {
        VERIFY(context_imm.context_id == R_dsgraph_structure::IMM_CTX_ID);
        return context_imm;
    }

    ICF R_dsgraph_structure& get_context(u32 id)
    {
        VERIFY(id == R_dsgraph_structure::IMM_CTX_ID); // be sure R1 doesn't go crazy
        return get_imm_context();
    }

    ICF void cleanup_contexts()
    {
        context_imm.reset();
        context_imm.context_id = R_dsgraph_structure::IMM_CTX_ID;
    }
#endif

    void CreateQuadIB();

public:
    CResourceManager* Resources{};
    ref_shader m_WireShader;
    ref_shader m_SelectionShader;
    ref_shader m_PortalFadeShader;
    ref_geom m_PortalFadeGeom;

    // Dynamic geometry streams
    _VertexStream Vertex;
    _IndexStream Index;

    IndexStagingBuffer QuadIB;
    IndexBufferHandle old_QuadIB;

protected:
#if RENDER == R_R1
    R_dsgraph_structure context_imm;
#else
    static_assert(R__NUM_CONTEXTS <= 32, "contexts_used_mask requires <= 32 contexts");
    R_dsgraph_structure contexts_pool[R__NUM_CONTEXTS];
    std::atomic<u32> contexts_used_mask{1u << R_dsgraph_structure::IMM_CTX_ID};
#endif
private:
    CGammaControl m_Gamma;

protected:
    bool b_loaded{};
};
} // namespace xray::render::RENDER_NAMESPACE
