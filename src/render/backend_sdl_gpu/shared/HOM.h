// HOM.h: interface for the CHOM class.
//
//////////////////////////////////////////////////////////////////////
#pragma once

#include "Include/xrRender/IRender.h"

class xrXRC;

namespace xray::render
{
class occTri; // render/frontend/occRasterizer.h (API-independent, shared by all backends)
} // namespace xray::render

namespace xray::render::RENDER_NAMESPACE
{

// Prints per-frame collider timings of an L0 xrXRC (cdb has no font/alert dependency) and resets them.
void DumpXrcStatistics(IGameFont& font, xrXRC& xrc);

class CHOM
#ifdef DEBUG
    : public IRenderPhaseCallback
#endif
{
private:
    struct HOMStatistics
    {
        CStatTimer Total;
        Lock TotalTimerLock;
        u32 FrustumTriangleCount;
        u32 VisibleTriangleCount;

        HOMStatistics() { FrameStart(); }
        void FrameStart()
        {
            Total.FrameStart();
            FrustumTriangleCount = 0;
            VisibleTriangleCount = 0;
        }

        void FrameEnd() { Total.FrameEnd(); }
    };

    xrXRC xrc;
    CDB::MODEL* m_pModel;
    occTri* m_pTris;
    size_t m_tris_count{0};
    BOOL bEnabled;
    Fmatrix m_xform;
    Fmatrix m_xform_01;

    mutable HOMStatistics stats;

    void Render(CFrustum& base);
    void Render_DB(CFrustum& base);

public:
    void Load();
    void Unload();
    void ResetForReload();
    [[nodiscard]] bool HasLoadedData() const noexcept { return m_pModel != nullptr; }
    [[nodiscard]] size_t EstimateMemoryBytes() const;

    void Disable();
    void Enable();

    Task& DispatchMTRender();

    BOOL visible(vis_data& vis) const;
    BOOL visible(const Fbox3& B) const;
    BOOL visible(const sPoly& P) const;
    BOOL visible(const Fbox2& B, float depth) const; // viewport-space (0..1)

    // CHOM is a member of the global RImplementation: constructed before main() and destroyed
    // after L3 unbinds the engine host, so neither may reach RHost(). The DEBUG render-phase
    // registration follows the device instead (CRender::create() / destroy()); both are idempotent.
    CHOM();
    ~CHOM();
    void OnDeviceCreate();
    void OnDeviceDestroy();

    void DumpStatistics(class IGameFont& font, class IPerformanceAlert* alert);
#ifdef DEBUG
    void OnRenderPhase() override;

private:
    bool m_render_phase_registered{};
#endif
};

[[nodiscard]] bool VerifyUnalignedHomPolyRead();
} // namespace xray::render::RENDER_NAMESPACE
