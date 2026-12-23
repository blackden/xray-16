#include "pch.hpp"

#include "UICursor.h"

#include "Static/UIStatic.h"
#include "Buttons/UIBtnHint.h"
#include "xrEngine/xr_input.h"

void CUICursor::InitInternal()
{
    m_static = xr_new<CUIStatic>("ui_ani_cursor");
    m_static->InitTextureEx("ui" DELIMITER "ui_ani_cursor", "hud" DELIMITER "cursor");
    Frect rect;
    rect.set(0.0f, 0.0f, 40.0f, 40.0f);
    m_static->SetTextureRect(rect);
    Fvector2 sz;
    sz.set(rect.rb);
    sz.x *= UICore::get_current_kx();

    m_static->SetWndSize(sz);
    m_static->SetStretchTexture(true);

    OnDeviceReset();
}

void CUICursor::OnDeviceReset()
{
    CRenderDevice& device = Device;
    device.UpdateWindowRects();

    // Mouse positions are logical window points (m_rcWindowClient), not render or drawable
    // pixels: the same mapping holds on 1x and Retina displays (#212).
    const int w = device.m_rcWindowClient.w;
    const int h = device.m_rcWindowClient.h;
    correction.x = UI_BASE_WIDTH / static_cast<float>(w > 0 ? w : 1);
    correction.y = UI_BASE_HEIGHT / static_cast<float>(h > 0 ? h : 1);

    // The system cursor can reach the whole client area when it fits on the window's own
    // display (was: display 0, compared with render pixels and `w - x`).
    SDL_Rect display{};
    const SDL_DisplayID displayId = device.m_sdlWnd ? SDL_GetDisplayForWindow(device.m_sdlWnd) : 0;
    if (displayId && SDL_GetDisplayBounds(displayId, &display))
        m_bound_to_system_cursor = display.w >= w && display.h >= h;
}

void CUICursor::OnUIReset()
{
    xr_delete(m_static);
    InitInternal();
}

CUICursor::CUICursor()
{
    InitInternal();
    Device.seqRender.Add(this, -3 /*2*/);
}
//--------------------------------------------------------------------
CUICursor::~CUICursor()
{
    xr_delete(m_static);
    Device.seqRender.Remove(this);
}

//--------------------------------------------------------------------
u32 last_render_frame = 0;
void CUICursor::OnRender()
{
    g_btnHint->OnRender();
    g_statHint->OnRender();

    if (!IsVisible())
        return;
#ifdef DEBUG
    VERIFY(last_render_frame != Device.dwFrame);
    last_render_frame = Device.dwFrame;

    if (bDebug)
    {
        CGameFont* F = UI().Font().pFontDI;
        F->SetAligment(CGameFont::alCenter);
        F->SetHeightI(0.02f);
        F->OutSetI(0.f, -0.9f);
        F->SetColor(0xffffffff);
        Fvector2 pt = GetCursorPosition();
        F->OutNext("%f-%f", pt.x, pt.y);
    }
#endif

    m_static->SetWndPos(vPos);
    m_static->Update();
    m_static->Draw();
}

void CUICursor::SetUICursorPosition(Fvector2 pos)
{
    vPos = pos;
    Ivector2 p;
    p.x = iFloor(vPos.x / correction.x);
    p.y = iFloor(vPos.y / correction.y);
    std::ignore = pInput->iSetMousePos(p);
}

void CUICursor::UpdateCursorPosition(Fvector2 pos)
{
    vPrevPos = vPos;
    if (pInput->IsExclusiveMode() || !m_bound_to_system_cursor)
    {
        constexpr float sens = 1.0f;
        vPos.x += pos.x * sens * correction.x;
        vPos.y += pos.y * sens * correction.y;
    }
    else
    {
        Ivector2 pti;
        pInput->iGetAsyncMousePos(pti);
        vPos.x = (float)pti.x * correction.x;
        vPos.y = (float)pti.y * correction.y;
    }
    clamp(vPos.x, 0.f, UI_BASE_WIDTH);
    clamp(vPos.y, 0.f, UI_BASE_HEIGHT);
}

void CUICursor::WarpToWindow(const CUIWindow* wnd, bool center /*= false*/)
{
    if (!wnd)
    {
        SetUICursorPosition({UI_BASE_WIDTH / 2.0f, UI_BASE_HEIGHT / 2.0f});
        return;
    }

    Fvector2 pos;
    wnd->GetAbsolutePos(pos);
    Fvector2 size = wnd->GetWndSize();
    if (center)
    {
        size.mul(0.5f);
        pos.add(size);
    }
    else
    {
        const Fvector2 sizeOfThird = Fvector2(size).div(3.0f);
        pos.add(size).sub(sizeOfThird);
    }
    SetUICursorPosition(pos);
}

Fvector2 CUICursor::GetCursorPosition() const
{
    return vPos;
}

Fvector2 CUICursor::GetCursorPositionDelta() const
{
    return {vPos.x - vPrevPos.x, vPos.y - vPrevPos.y};
}
