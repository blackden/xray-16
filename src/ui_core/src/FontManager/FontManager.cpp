#include "pch.hpp"
#include "FontManager/FontManager.h"

CFontManager::CFontManager()
{
    m_all_fonts.push_back(&pFontMedium);  // used cpp
    m_all_fonts.push_back(&pFontDI);      // used cpp
    m_all_fonts.push_back(&pFontArial14); // used xml
    m_all_fonts.push_back(&pFontGraffiti19Russian);
    m_all_fonts.push_back(&pFontGraffiti22Russian);
    m_all_fonts.push_back(&pFontLetterica16Russian);
    m_all_fonts.push_back(&pFontLetterica18Russian);
    m_all_fonts.push_back(&pFontGraffiti32Russian);
    m_all_fonts.push_back(&pFontGraffiti50Russian);
    m_all_fonts.push_back(&pFontLetterica25);
    m_all_fonts.push_back(&pFontStat);

    FONTS_VEC_IT it = m_all_fonts.begin();
    FONTS_VEC_IT it_e = m_all_fonts.end();
    for (; it != it_e; ++it)
        (**it) = NULL;

    InitializeFonts();
}

void CFontManager::InitializeFonts()
{
    InitializeFont(pFontMedium, "hud_font_medium");
    InitializeFont(pFontDI, "hud_font_di", IUIFont::fsGradient | IUIFont::fsDeviceIndependent);
    InitializeFont(pFontArial14, "ui_font_arial_14");
    InitializeFont(pFontGraffiti19Russian, "ui_font_graffiti19_russian");
    InitializeFont(pFontGraffiti22Russian, "ui_font_graffiti22_russian");
    InitializeFont(pFontLetterica16Russian, "ui_font_letterica16_russian");
    InitializeFont(pFontLetterica18Russian, "ui_font_letterica18_russian");
    InitializeFont(pFontGraffiti32Russian, "ui_font_graff_32");
    InitializeFont(pFontGraffiti50Russian, "ui_font_graff_50");
    InitializeFont(pFontLetterica25, "ui_font_letter_25");
    InitializeFont(pFontStat, "stat_font", IUIFont::fsDeviceIndependent);
}

LPCSTR CFontManager::GetFontTexName(LPCSTR section)
{
    constexpr pcstr tex_names[] = {"texture800", "texture", "texture1600"};
    int def_idx = 1; // default 1024x768
    int idx = def_idx;

    const u32 h = xray::ui::FrameState().height;

    if (h <= 600)
        idx = 0;
    else if (h <= 1024)
        idx = 1;
    else
        idx = 2;

    while (idx >= 0)
    {
        if (pSettings->line_exist(section, tex_names[idx]))
            return pSettings->r_string(section, tex_names[idx]);
        --idx;
    }
    return pSettings->r_string(section, tex_names[def_idx]);
}

void CFontManager::InitializeFont(IUIFont*& F, LPCSTR section, u32 flags)
{
    LPCSTR font_tex_name = GetFontTexName(section);
    R_ASSERT(font_tex_name);

    LPCSTR sh_name = pSettings->r_string(section, "shader");
    if (!F)
        F = xray::ui::FontFactory().CreateFont(section, sh_name, font_tex_name, static_cast<u8>(flags));
    else
        F->Initialize(sh_name, font_tex_name);

    R_ASSERT2(F, section);

    // `size` of a device-independent font is a fraction of the render target height (already
    // resolution independent); of a pixel font it is its height in 1x pixels (else the texture
    // `height`). Auto HiDPI leaves EffectiveFontScale() at 1 so pixel fonts are not doubled on top
    // of physical ComputeLayout() and `texture1600`, while manual `ui_scale` overrides apply via
    // IUIFont::SetScale (SetHeight is device-independent only).
    const bool device_independent = flags & IUIFont::fsDeviceIndependent;
    float authored_pixels = 0.0f;
    if (pSettings->line_exist(section, "size"))
    {
        const float sz = pSettings->r_float(section, "size");
        if (device_independent)
            F->SetHeightI(sz);
        else
            authored_pixels = sz;
    }
    const float texture_pixels = F->GetHeight() / F->GetScale(); // Initialize() reset: 1x height
    const float scale =
        xray::ui::EffectiveFontScale(xray::ui::Context().display_scale, xray::ui::Context().display_scale_auto);
    F->SetScale(xray::ui::FontScale(device_independent, authored_pixels, texture_pixels, scale));

    if (pSettings->line_exist(section, "interval"))
        F->SetInterval(pSettings->r_fvector2(section, "interval"));
}

CFontManager::~CFontManager()
{
    FONTS_VEC_IT it = m_all_fonts.begin();
    FONTS_VEC_IT it_e = m_all_fonts.end();
    for (; it != it_e; ++it)
    {
        xray::ui::FontFactory().DestroyFont(**it);
        **it = nullptr;
    }
}

void CFontManager::Render()
{
    FONTS_VEC_IT it = m_all_fonts.begin();
    FONTS_VEC_IT it_e = m_all_fonts.end();
    for (; it != it_e; ++it)
        (**it)->OnRender();
}

void CFontManager::OnUIReset()
{
    InitializeFonts();
}
