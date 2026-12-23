#pragma once

// Transitional legacy header of L2 `ui_core` (M3.5 #37): kept for L4 includes. The shader type is
// the ui_core handle (no render headers); render calls go through xray::ui::RenderBackend().

#include "ui_core/IUICore.hpp"
#include "ui_core/IUIRenderBackend.hpp"
#include "ui_core/UIScale.hpp"

#include "xrCore/_plane2.h"
#include "xrCore/_vector2.h"
#include "xrCore/_rect.h"
#include "xrCore/FixedVector.h"

using ui_shader = xray::ui::ShaderHandle;
using IUIRenderBackend = xray::ui::IUIRenderBackend;

using xray::ui::UI_BASE_HEIGHT;
using xray::ui::UI_BASE_WIDTH;

// Legacy spelling of xray::ui::RenderBackend() for widget and L4 draw code.
inline IUIRenderBackend& UIRender()
{
    return xray::ui::RenderBackend();
}

enum EUIItemAlign
{
    alNone = 0x0000,
    alLeft = 0x0001,
    alRight = 0x0002,
    alTop = 0x0004,
    alBottom = 0x0008,
    alCenter = 0x0010
};

struct S2DVert
{
    Fvector2 pt;
    Fvector2 uv;
    S2DVert() {}
    S2DVert(float pX, float pY, float tU, float tV)
    {
        pt.set(pX, pY);
        uv.set(tU, tV);
    }
    void set(float pt_x, float pt_y, float uv_x, float uv_y)
    {
        pt.set(pt_x, pt_y);
        uv.set(uv_x, uv_y);
    }
    void set(const Fvector2& _pt, const Fvector2& _uv)
    {
        pt.set(_pt);
        uv.set(_uv);
    }
    void rotate_pt(const Fvector2& pivot, const float cosA, const float sinA, const float kx);
};

constexpr u32 UI_FRUSTUM_MAXPLANES = 12;
constexpr u32 UI_FRUSTUM_SAFE = (UI_FRUSTUM_MAXPLANES * 4);
typedef svector<S2DVert, UI_FRUSTUM_SAFE> sPoly2D;

class C2DFrustum
{
    svector<Fplane2, UI_FRUSTUM_MAXPLANES> planes;
    Frect m_rect;

public:
    void CreateFromRect(const Frect& rect);
    sPoly2D* ClipPoly(sPoly2D& S, sPoly2D& D) const;
};

// L3-owned (`xrEngine/device.cpp`); declared here only for L4 widgets until M4.1. ui_core itself
// reads xray::ui::FrameState().rendering.
extern bool g_bRendering;
