#pragma once

// L2 `ui_core` (M3.5 #37): font contract. The engine font (`CGameFont`, L3) implements it;
// widgets and the font manager only see `IUIFont`. `CGameFont` also implements the L2 `render`
// font `IGameFont` (M3.4 #36; rule L2->L2 keeps the two types apart) and re-exports the
// constants below, so `CGameFont::alCenter` / `CGameFont::fsDeviceIndependent` keep working.

#include "xrCore/xr_types.h"
#include "xrCore/_vector2.h"
#include "xrCore/Text/StringConversion.hpp"

#include <cstdarg>
#include <utility>

class XR_NOVTABLE IUIFont
{
public:
    enum EAligment : u8
    {
        alLeft = 0,
        alRight,
        alCenter
    };
    enum : u8
    {
        fsGradient = (1 << 0),
        fsDeviceIndependent = (1 << 1),
        fsValid = (1 << 2),
        fsMultibyte = (1 << 3),
    };

public:
    virtual ~IUIFont() = 0;

    // Reloads the texture metrics; resets the height and the scale (SetScale) to 1x.
    virtual void Initialize(pcstr shader, pcstr texture) = 0;
    virtual void SetColor(u32 C) = 0;
    virtual u32 GetColor() const = 0;
    // Device-independent fonts only (`fsDeviceIndependent`): height as a fraction of the render
    // target height (SetHeightI) or in pixels (SetHeight).
    virtual void SetHeightI(float S) = 0;
    virtual void SetHeight(float S) = 0;
    // Rendered height in pixels: the 1x height times GetScale().
    virtual float GetHeight() const = 0;
    // Render scale of the glyphs (height, advance, measured width, wrapping); any font kind.
    // The UI font manager sets the HiDPI `display_scale` (#101) on pixel fonts. <= 0 / NaN -> 1.
    virtual void SetScale(float scale) = 0;
    virtual float GetScale() const = 0;
    virtual void SetInterval(float x, float y) = 0;
    virtual void SetInterval(const Fvector2& v) = 0;
    virtual void SetAligment(EAligment aligment) = 0;
    virtual float SizeOf_(pcstr s) = 0;
    virtual float SizeOf_(const xr_wide_char* wsStr) = 0;
    virtual float SizeOf_(const char cChar) = 0; // only ANSI
    virtual float CurrentHeight_() = 0;
    virtual void OutSetI(float x, float y) = 0;
    virtual void OutSet(float x, float y) = 0;
    virtual Fvector2 GetPosition() const = 0;
    virtual void MasterOut(bool bCheckDevice, bool bUseCoords, bool bScaleCoords, bool bUseSkip, float _x, float _y,
                           float _skip, pcstr fmt, va_list p) = 0;
    virtual u32 smart_strlen(pcstr S) = 0;
    // Returns the count of actions plus the total text size of all actions.
    virtual std::pair<u32, u32> get_actions_text_length(pcstr str) = 0;
    virtual bool IsMultibyte() const = 0;
    virtual u16 SplitByWidth(u16* puBuffer, u16 uBufferSize, float fTargetWidth, pcstr pszText) = 0;
    virtual u16 GetCutLengthPos(float fTargetWidth, pcstr pszText) = 0;
    virtual void OutI(float _x, float _y, pcstr fmt, ...) = 0;
    virtual void Out(float _x, float _y, pcstr fmt, ...) = 0;
    virtual void OutNext(pcstr fmt, ...) = 0;
    virtual void OutNextVA(pcstr format, va_list args) = 0;
    virtual void OutSkip(float val = 1.f) = 0;
    virtual void OnRender() = 0;
    virtual void Clear() = 0;
    // Debug name (font section in the game settings); never null, "" when unknown or in
    // non-DEBUG builds. Not pure, so test doubles need not override it.
    [[nodiscard]] virtual pcstr GetFontName() const { return ""; }
};

inline IUIFont::~IUIFont() = default;

namespace xray::ui
{
// Creates engine fonts for the UI font manager (L3: `new CGameFont(...)`).
class IUIFontFactory
{
public:
    virtual ~IUIFontFactory() = default;

    // `section` names the font in the game settings (debug name only).
    [[nodiscard]] virtual IUIFont* CreateFont(pcstr section, pcstr shader, pcstr texture, u8 flags) = 0;
    virtual void DestroyFont(IUIFont* font) noexcept = 0;
};
} // namespace xray::ui
