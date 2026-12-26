#include "stdafx.h"

#include "r__pixel_calculator.h"
#include "shared/FBasicVisual.h"

namespace xray::render::RENDER_NAMESPACE
{
static constexpr u32 rt_dimensions = 1024;

void r_pixel_calculator::begin()
{
    rt.create("$user$pixel_calculator_rt", rt_dimensions, rt_dimensions, HW.Caps.fTarget);
    zb.create("$user$pixel_calculator_zb", rt_dimensions, rt_dimensions, HW.Caps.fDepth, 1, {CRT::CreateSurface});

    RCache.set_RT(rt->pRT);
#if defined(USE_OGL)
    RCache.set_ZB(zb->pRT);
#elif defined(USE_SDL_GPU)
    RCache.set_ZB(zb->pZRT);
#endif

    R_ASSERT(RHost().RenderBegin());
}

void r_pixel_calculator::end()
{
    RHost().RenderEnd();

    RCache.set_RT(RImplementation.Target->get_base_rt());
    RCache.set_ZB(RImplementation.Target->get_base_zb());

    zb = nullptr;
    rt = nullptr;
}

r_aabb_ssa r_pixel_calculator::calculate(dxRender_Visual* V)
{
#if defined(USE_OGL) || defined(USE_SDL_GPU)
    VERIFY(!"Not implemented!");
    return {};
#else
#error No graphics API selected or enabled!
#endif
}

void r_pixel_calculator::run()
{
    Log("----- ssa build start -----");
    begin();
    for (u32 it = 0; it < RImplementation.Visuals.size(); it++)
    {
        if (0 == dynamic_cast<IRender_Mesh*>(RImplementation.Visuals[it]))
            continue;
        Msg("*%d*", it);
        calculate((dxRender_Visual*)RImplementation.Visuals[it]);
    }
    end();
    Log("----- ssa build end -----");
}
} // namespace xray::render::RENDER_NAMESPACE
