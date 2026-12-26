// occRasterizer debug drawing (M3.3 #35): the software rasterizer itself lives in
// xrRenderFrontend (render/frontend/occRasterizer.h); its debug view needs the GL backend.
#include "stdafx.h"
#include "render/frontend/occRasterizer.h"

#ifdef DEBUG
#include "xrRender_console.h"
#endif

namespace xray::render
{
using namespace RENDER_NAMESPACE;

void occRasterizer::on_dbg_render()
{
#ifdef DEBUG
    if (!ps_r2_ls_flags_ext.is(R_FLAGEXT_HOM_DEPTH_DRAW))
    {
        dbg_HOM_draw_initialized = false;
        return;
    }

    for (int i = 0; i < occ_dim_0; ++i)
    {
        for (int j = 0; j < occ_dim_0; ++j)
        {
            if (RHost().IsDebugMode())
            {
                Fvector quad, left_top, right_bottom, box_center, box_r;
                quad.set((float)j - occ_dim_0 / 2.f, -((float)i - occ_dim_0 / 2.f), (float)bufDepth_0[i][j] / occQ_s32);

                float z = -RDevice().mProject._43 / (float)(RDevice().mProject._33 - quad.z);
                left_top.set(quad.x * z / RDevice().mProject._11 / (occ_dim_0 / 2.f),
                             quad.y * z / RDevice().mProject._22 / (occ_dim_0 / 2.f), z);
                right_bottom.set((quad.x + 1) * z / RDevice().mProject._11 / (occ_dim_0 / 2.f),
                                 (quad.y + 1) * z / RDevice().mProject._22 / (occ_dim_0 / 2.f), z);

                box_center.set((right_bottom.x + left_top.x) / 2, (right_bottom.y + left_top.y) / 2, z);
                box_r = right_bottom;
                box_r.sub(box_center);

                RDevice().mInvView.transform(box_center);
                RDevice().mInvView.transform_dir(box_r);

                pixel_box& tmp = dbg_pixel_boxes[i * occ_dim_0 + j];
                tmp.center = box_center;
                tmp.radius = box_r;
                tmp.z = quad.z;
                dbg_HOM_draw_initialized = true;
            }

            if (!dbg_HOM_draw_initialized)
                return;

            pixel_box& tmp = dbg_pixel_boxes[i * occ_dim_0 + j];
            Fmatrix Transform;
            Transform.identity();
            Transform.translate(tmp.center);

            // draw wire
            RHost().SetNearer(TRUE);

            RCache.set_Shader(RImplementation.m_SelectionShader);
            RCache.dbg_DrawOBB(Transform, tmp.radius,
                               color_xrgb(u32(255 * pow(tmp.z, 20.f)), u32(255 * (1 - pow(tmp.z, 20.f))), 0));
            RHost().SetNearer(FALSE);
        }
    }
#endif
}

static BOOL test_Level(occD* depth, int dim, float _x0, float _y0, float _x1, float _y1, occD z)
{
    int x0 = iFloor(_x0 * dim + .5f);
    clamp(x0, 0, dim - 1);
    int x1 = iFloor(_x1 * dim + .5f);
    clamp(x1, x0, dim - 1);
    int y0 = iFloor(_y0 * dim + .5f);
    clamp(y0, 0, dim - 1);
    int y1 = iFloor(_y1 * dim + .5f);
    clamp(y1, y0, dim - 1);

    for (int y = y0; y <= y1; y++)
    {
        occD* base = depth + y * dim;
        occD* it = base + x0;
        occD* end = base + x1;
        for (; it <= end; it++)
            if (z < *it)
                return TRUE;
    }
    return FALSE;
}

BOOL occRasterizer::test(float _x0, float _y0, float _x1, float _y1, float _z)
{
    occD z = df_2_s32up(_z) + 1;
    return test_Level(get_depth_level(0), occ_dim_0, _x0, _y0, _x1, _y1, z);
    /*
    if	(test_Level(get_depth_level(2),occ_dim_2,_x0,_y0,_x1,_y1,z))
    {
        // Visbible on level 2 - test level 0
        return test_Level(get_depth_level(0),occ_dim_0,_x0,_y0,_x1,_y1,z);
    }
    return FALSE;
    */
}
} // namespace xray::render
