#pragma once

#include "ui_core/IUICore.hpp"

class CUIWindow;
class CUIStatic;

class CUICursor : public xray::ui::IUIRenderable, public xray::ui::DeviceResetListener, public xray::ui::UIResetListener
{
    Fvector2 vPos{};
    CUIStatic* m_static{};
    Fvector2 vPrevPos{};
    Fvector2 correction;
    bool bVisible{};
    bool m_bound_to_system_cursor{};

    void InitInternal();

public:
    CUICursor();
    ~CUICursor() override;

    void Show() { bVisible = true; }
    void Hide() { bVisible = false; }

    [[nodiscard]]
    bool IsVisible() const
    {
        return bVisible;
    }

    void OnRender() override;
    void OnDeviceReset() override;
    void OnUIReset() override;

    void WarpToWindow(const CUIWindow* wnd, bool center = false);
    void UpdateCursorPosition(Fvector2 pos);

    void SetUICursorPosition(Fvector2 pos);

    [[nodiscard]]
    Fvector2 GetCursorPosition() const;

    [[nodiscard]]
    Fvector2 GetCursorPositionDelta() const;
};
