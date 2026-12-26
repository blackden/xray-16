#pragma once

#include "Include/xrRender/RainRender.h"

namespace xray::render::RENDER_NAMESPACE
{
bool StepRainDrop(RainState& owner, RainState::Item& one, const Fvector& vEye, const Fplane& src_plane,
                  u32 dwTimeGlobal, float dt, float source_radius, float source_offset, float max_distance);

class dxRainRender : public IRainRender
{
public:
    dxRainRender();
    virtual ~dxRainRender();
    virtual void Copy(IRainRender& _in);

    void Render(RainState& owner) override;

    virtual const Fsphere& GetDropBounds() const;

private:
    // Visualization	(rain)
    ref_shader SH_Rain;
    ref_geom hGeom_Rain;

    // Visualization	(drops)
    IRender_DetailModel* DM_Drop;
    ref_geom hGeom_Drops;
};
} // namespace xray::render::RENDER_NAMESPACE
