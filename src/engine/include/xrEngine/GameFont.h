#pragma once

#include "xrEngine/IGameFont.hpp"
#include "xrCommon/xr_vector.h"
#include "xrCore/_vector3d.h"
#ifdef DEBUG
#include "xrCore/xrstring.h"
#endif

#include "Include/xrRender/FontRender.h" // IFontRender, FontVertex
#include "ui_core/IUIFont.hpp"

#include <memory>

extern int ps_ui_vector_fonts;
extern float ps_ui_font_scale;

// Engine font: the L2 `render` font (`IGameFont`, stats / debug text) and the L2 `ui_core` font
// contract (`IUIFont`, widgets and the UI font manager) are one object. The two interfaces
// declare the same members; one override below implements both.
class CGameFont final : public IGameFont, public IUIFont
{
public:
    // Both bases define the alignment and flag constants; the UI ones are the class's own so that
    // `CGameFont::alCenter` / `CGameFont::fsDeviceIndependent` stay unambiguous.
    using EAligment = IUIFont::EAligment;
    using IUIFont::alCenter;
    using IUIFont::alLeft;
    using IUIFont::alRight;
    using IUIFont::fsDeviceIndependent;
    using IUIFont::fsGradient;
    using IUIFont::fsMultibyte;
    using IUIFont::fsValid;

private:
    struct String
    {
        string2048 string;
        float x, y;
        float height;
        u32 c;
        EAligment align;
    };

    struct VectorFontState;

protected:
    Fvector2 vHalfPixel{};
    Ivector2 vTS{};
    EAligment eCurrentAlignment{alLeft};
    u8 uFlags{};
    u32 dwCurrentColor{};
    float fCurrentHeight{};
    float fCurrentX{};
    float fCurrentY{};
    Fvector2 vInterval{};
    float fHeight{};
    float fXStep{};
    float fYStep{};
    float fTCHeight{};
    float fScale{1.0f}; // IUIFont::SetScale: glyph quads, advances and measurements
    u32 nNumChars{256};
    xr_vector<String> strings;
    Fvector* TCMap{};
    IFontRender* pFontRender{};
    xr_vector<FontVertex> m_quads; // one draw batch, reused between frames
    bool m_is_vector{false};
    std::unique_ptr<VectorFontState> m_vec;

protected:
    const Fvector& GetCharTC(u16 c) const { return TCMap[c]; }
    void ImprintChar(const Fvector& l, float& X, float Y, float Y2, u32 clr, u32 clr2, const xr_wide_char* wsStr,
                     int j);
    void InitializeInternal(pcstr shader, pcstr texture, pcstr explicit_ttf, float explicit_size_768p);
    bool TryInitVectorFont(pcstr cShader, pcstr cTextureName, pcstr explicit_ttf, float explicit_size_768p);
    float GlyphAdvance(xr_wide_char wc);
    void ImprintVectorChar(xr_wide_char wc, float& X, float Y, float S, float ratio_x, float ratio_y, u32 clr,
                           u32 clr2);

public:
    CGameFont(pcstr section, u8 flags = 0);
    CGameFont(pcstr shader, pcstr texture, u8 flags = 0);
    virtual ~CGameFont();

    virtual void Initialize(pcstr shader, pcstr texture) override;
    virtual void SetColor(u32 C) override { dwCurrentColor = C; }
    virtual u32 GetColor() const override { return dwCurrentColor; }
    virtual void SetHeightI(float S) override;
    virtual void SetHeight(float S) override;
    virtual float GetHeight() const override { return fCurrentHeight * fScale; };
    virtual void SetScale(float scale) override;
    virtual float GetScale() const override { return fScale; }
    virtual void SetInterval(float x, float y) override { vInterval.set(x, y); };
    virtual void SetInterval(const Fvector2& v) override { vInterval.set(v); };
    virtual void SetAligment(EAligment aligment) override { eCurrentAlignment = aligment; }
    virtual void SetAligment(IGameFont::EAligment aligment) override
    {
        eCurrentAlignment = static_cast<EAligment>(aligment);
    }
    virtual float SizeOf_(pcstr s) override;
    virtual float SizeOf_(const xr_wide_char* wsStr) override;
    virtual float SizeOf_(const char cChar); // only ANSII
    virtual float CurrentHeight_() override;
    virtual void OutSetI(float x, float y) override;
    virtual void OutSet(float x, float y) override;
    virtual Fvector2 GetPosition() const override { return {fCurrentX, fCurrentY}; }
    virtual void MasterOut(bool bCheckDevice, bool bUseCoords, bool bScaleCoords, bool bUseSkip, float _x, float _y,
                           float _skip, pcstr fmt, va_list p) override;
    virtual u32 smart_strlen(pcstr S) override;
    virtual std::pair<u32, u32>
    get_actions_text_length(pcstr s) override; // returns count of actions plus total text size of all actions
    virtual bool IsMultibyte() const override { return (uFlags & fsMultibyte); };
    virtual u16 SplitByWidth(u16* puBuffer, u16 uBufferSize, float fTargetWidth, pcstr pszText) override;
    virtual u16 GetCutLengthPos(float fTargetWidth, pcstr pszText) override;
    virtual void OutI(float _x, float _y, pcstr fmt, ...) override;
    virtual void Out(float _x, float _y, pcstr fmt, ...) override;
    virtual void OutNext(pcstr fmt, ...) override;
    virtual void OutNextVA(pcstr format, va_list args) override;
    virtual void OutSkip(float val = 1.f) override;
    virtual void OnRender() override;
    virtual void Clear() override { strings.clear(); }
#ifdef DEBUG
    pcstr GetFontName() const override { return m_font_name.size() ? m_font_name.c_str() : ""; }

    shared_str m_font_name;
#endif
};

// SetAligment(IGameFont::EAligment) casts and uFlags mixes both flag sets: keep the values equal.
static_assert(int(IGameFont::alLeft) == int(IUIFont::alLeft) && int(IGameFont::alRight) == int(IUIFont::alRight) &&
              int(IGameFont::alCenter) == int(IUIFont::alCenter));
static_assert(int(IGameFont::fsGradient) == int(IUIFont::fsGradient) &&
              int(IGameFont::fsDeviceIndependent) == int(IUIFont::fsDeviceIndependent) &&
              int(IGameFont::fsValid) == int(IUIFont::fsValid) &&
              int(IGameFont::fsMultibyte) == int(IUIFont::fsMultibyte));
