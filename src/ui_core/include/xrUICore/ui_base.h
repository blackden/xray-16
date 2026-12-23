#pragma once

// Legacy UI core of L2 `ui_core` (M3.5 #37): implements xray::ui::IUICore over the engine
// services of xray::ui::Context(). Created and owned by the game module (GEnv.UI).

#include "ui_defs.h"
#include "ui_debug.h"
#include "ui_focus.h"
#include "FontManager/FontManager.h"

#include "ui_core/IUICore.hpp"

#include "xrCommon/xr_vector.h"
#include "xrCommon/xr_stack.h"

class CUICursor;
class CUIGameCustom;

class UICore final : public xray::ui::IUICore, public xray::ui::DeviceResetListener, public xray::ui::UIResetListener
{
    C2DFrustum m_2DFrustum;
    C2DFrustum m_2DFrustumPP;
    C2DFrustum m_FrustumLIT;

    bool m_bPostprocess;

    CFontManager* m_pFontManager;
    CUICursor* m_pUICursor;
    CUIDebugger m_debugger;
    CUIFocusSystem m_focusSystem;

    Fvector2 m_pp_scale_;
    Fvector2 m_scale_;
    Fvector2* m_current_scale;

    xray::ui::UILayout m_layout;
    float m_display_scale{1.0f};

public:
    xr_stack<Frect> m_Scissors;

    UICore();
    ~UICore() override;
    void ReadTextureInfo();
    CFontManager& Font() { return *m_pFontManager; }
    CUICursor& GetUICursor() { return *m_pUICursor; }
    auto& Focus() { return m_focusSystem; }
    auto& Debugger() { return m_debugger; }
    IUIRenderBackend& Render() const { return xray::ui::RenderBackend(); }
    IC float ClientToScreenScaledX(float left) const { return left * m_current_scale->x; };
    IC float ClientToScreenScaledY(float top) const { return top * m_current_scale->y; };
    void ClientToScreenScaled(Fvector2& dest, float left, float top) const;
    void ClientToScreenScaled(Fvector2& src_and_dest) const override;
    void ClientToScreenScaledWidth(float& src_and_dest) const;
    void ClientToScreenScaledHeight(float& src_and_dest) const;
    void AlignPixel(float& src_and_dest) const;

    const C2DFrustum& ScreenFrustum() const { return (m_bPostprocess) ? m_2DFrustumPP : m_2DFrustum; }
    C2DFrustum& ScreenFrustumLIT() { return m_FrustumLIT; }
    void PushScissor(const Frect& r, bool overlapped = false) override;
    void PopScissor() override;
    [[nodiscard]] std::size_t ScissorDepth() const noexcept override { return m_Scissors.size(); }

    void pp_start();
    void pp_stop();
    void RenderFont() override;

    void OnDeviceReset() override;
    void OnUIReset() override;

    [[nodiscard]] float DisplayScale() const noexcept override { return m_display_scale; }
    [[nodiscard]] const xray::ui::UILayout& Layout() const noexcept override { return m_layout; }

    static bool is_widescreen();
    static float get_current_kx();
    static shared_str get_xml_name(pcstr path, pcstr fn);

    IUIRenderBackend::ePointType m_currentPointType;
};

extern CUICursor& GetUICursor();
extern UICore& UI();
