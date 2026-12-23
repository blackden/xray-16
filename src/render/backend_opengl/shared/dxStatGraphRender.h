#pragma once

#include "Include/xrRender/StatGraphRender.h"

namespace xray::render::RENDER_NAMESPACE
{
class dxStatGraphRender : public IStatGraphRender
{
public:
    virtual void Copy(IStatGraphRender& _in);

    virtual void OnDeviceCreate();
    virtual void OnDeviceDestroy();
    virtual void OnRender(StatGraphData& owner);

private:
    void RenderBack(StatGraphData& owner);
    static void RenderBars(StatGraphData& owner, FVF::L** ppv, StatGraphData::ElementsDeq& pelements);
    void RenderBarLines(StatGraphData& owner, FVF::L** ppv, StatGraphData::ElementsDeq& pelements) const;
    void RenderLines(StatGraphData& owner, FVF::L** ppv, StatGraphData::ElementsDeq& pelements) const;
    static void RenderMarkers(StatGraphData& owner, FVF::L** ppv, StatGraphData::MarkersDeq& pmarkers);

private:
    ref_geom hGeomTri;
    ref_geom hGeomLine;
};
} // namespace xray::render::RENDER_NAMESPACE
