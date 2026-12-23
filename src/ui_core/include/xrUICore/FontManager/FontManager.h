#pragma once

#include "ui_core/IUICore.hpp"
#include "ui_core/IUIFont.hpp"
#include "xrCommon/xr_vector.h"

struct CFontManager : public xray::ui::UIResetListener
{
    CFontManager();
    ~CFontManager();

    typedef xr_vector<IUIFont**> FONTS_VEC;
    typedef FONTS_VEC::iterator FONTS_VEC_IT;
    FONTS_VEC m_all_fonts;
    void Render();

    // hud font
    IUIFont* pFontMedium;
    IUIFont* pFontDI;

    IUIFont* pFontArial14;
    IUIFont* pFontGraffiti19Russian;
    IUIFont* pFontGraffiti22Russian;
    IUIFont* pFontLetterica16Russian;
    IUIFont* pFontLetterica18Russian;
    IUIFont* pFontGraffiti32Russian;
    IUIFont* pFontGraffiti50Russian;
    IUIFont* pFontLetterica25;
    IUIFont* pFontStat;

    void InitializeFonts();
    void InitializeFont(IUIFont*& F, LPCSTR section, u32 flags = 0);
    LPCSTR GetFontTexName(LPCSTR section);

    void OnUIReset() override;
};
