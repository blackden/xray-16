// occRasterizer.cpp: implementation of the occRasterizer class.
//
//////////////////////////////////////////////////////////////////////

#include "pch.hpp"
#include "render/frontend/occRasterizer.h"

namespace xray::render
{
occRasterizer Raster;

static void propagade_depth(LPVOID p_dest, LPVOID p_src, int dim)
{
    occD* dest = (occD*)p_dest;
    occD* src = (occD*)p_src;

    for (int y = 0; y < dim; y++)
    {
        for (int x = 0; x < dim; x++)
        {
            occD* base0 = src + (y * 2 + 0) * (dim * 2) + (x * 2);
            occD* base1 = src + (y * 2 + 1) * (dim * 2) + (x * 2);
            occD f1 = base0[0];
            occD f2 = base0[1];
            occD f3 = base1[0];
            occD f4 = base1[1];
            occD f = f1;
            if (f2 > f)
                f = f2;
            if (f3 > f)
                f = f3;
            if (f4 > f)
                f = f4;
            dest[y * dim + x] = f;
        }
    }
}

//////////////////////////////////////////////////////////////////////
// Construction/Destruction
//////////////////////////////////////////////////////////////////////

occRasterizer::occRasterizer()
#ifdef DEBUG
    : dbg_HOM_draw_initialized(false)
#endif
{
    ZeroMemory(bufFrame, sizeof(bufFrame));
    ZeroMemory(bufDepth, sizeof(bufDepth));
    ZeroMemory(bufDepth_0, sizeof(bufDepth_0));
    ZeroMemory(bufDepth_1, sizeof(bufDepth_1));
    ZeroMemory(bufDepth_2, sizeof(bufDepth_2));
    ZeroMemory(bufDepth_3, sizeof(bufDepth_3));
}

occRasterizer::~occRasterizer() {}
void occRasterizer::clear()
{
    size_t size = occ_dim * occ_dim;
    float f = 1.f;
    ZeroMemory(bufFrame, sizeof(bufFrame));
    MemFill32(bufDepth, *(u32*)(&f), size);
}

BOOL shared(occTri* T1, occTri* T2);

void occRasterizer::propagade()
{
    ZoneScoped;

    // Clip-and-propagade zero level
    occTri** pFrame = get_frame();
    float* pDepth = get_depth();
    for (int y = 0; y < occ_dim_0; y++)
    {
        for (int x = 0; x < occ_dim_0; x++)
        {
            int ox = x + 2, oy = y + 2;

            // Y2-connect
            int pos = oy * occ_dim + ox;
            int pos_up = pos - occ_dim;
            int pos_down = pos + occ_dim;
            int pos_down2 = pos_down + occ_dim;

            occTri* Tu1 = pFrame[pos_up];
            if (Tu1)
            {
                // We has pixel 1scan up
                if (shared(Tu1, pFrame[pos_down]))
                {
                    // We has pixel 1scan down
                    float ZR = (pDepth[pos_up] + pDepth[pos_down]) / 2;
                    if (ZR < pDepth[pos])
                    {
                        pFrame[pos] = Tu1;
                        pDepth[pos] = ZR;
                    }
                }
                else if (shared(Tu1, pFrame[pos_down2]))
                {
                    // We has pixel 2scan down
                    float ZR = (pDepth[pos_up] + pDepth[pos_down2]) / 2;
                    if (ZR < pDepth[pos])
                    {
                        pFrame[pos] = Tu1;
                        pDepth[pos] = ZR;
                    }
                }
            }

            //
            float d = pDepth[pos];
            clamp(d, -1.99f, 1.99f);
            bufDepth_0[y][x] = df_2_s32(d);
        }
    }

    // Propagate other levels
    propagade_depth(bufDepth_1, bufDepth_0, occ_dim_1);
    propagade_depth(bufDepth_2, bufDepth_1, occ_dim_2);
    propagade_depth(bufDepth_3, bufDepth_2, occ_dim_3);
}

} // namespace xray::render
