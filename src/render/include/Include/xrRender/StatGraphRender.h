#ifndef StatGraphRender_included
#define StatGraphRender_included
#pragma once

#include "xrCommon/xr_deque.h"
#include "xrCommon/xr_vector.h"

namespace xray::render
{
// What a stat graph draws (M3.4 #36: L3 `CStatGraph` derives from it; the backend reads only this).
struct StatGraphData
{
    enum EStyle
    {
        stBar,
        stCurve,
        stBarLine,
        stPoint,
        stVert,
        stHor,
    };

    struct SElement
    {
        u32 color;
        float data;
        SElement(float d, u32 clr)
        {
            color = clr;
            data = d;
        }
    };
    using ElementsDeq = xr_deque<SElement>;

    struct SSubGraph
    {
        EStyle style;
        ElementsDeq elements;
        SSubGraph(EStyle s) { style = s; }
        void SetStyle(EStyle s) { style = s; }
    };
    using SubGraphVec = xr_vector<SSubGraph>;

    struct SMarker
    {
        EStyle m_eStyle;
        float m_fPos;
        u32 m_dwColor;
    };
    using MarkersDeq = xr_deque<SMarker>;

    SubGraphVec subgraphs;
    float mn, mx;
    u32 max_item_count;
    Fvector2 lt, rb;
    Ivector2 grid;
    Fvector2 grid_step;
    u32 grid_color;
    u32 base_color;
    u32 rect_color;
    u32 back_color;
    MarkersDeq m_Markers;
};
} // namespace xray::render

class IStatGraphRender
{
public:
    virtual ~IStatGraphRender() { ; }
    virtual void Copy(IStatGraphRender& _in) = 0;

    virtual void OnDeviceCreate() = 0;
    virtual void OnDeviceDestroy() = 0;
    virtual void OnRender(xray::render::StatGraphData& owner) = 0;
};

#endif //	StatGraphRender_included
