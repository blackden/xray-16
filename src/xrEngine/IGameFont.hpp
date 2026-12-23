#pragma once

// Engine font interface (L3). Its API is the L2 `ui_core` font contract (M3.5 #37): CGameFont
// is an IUIFont, so UI widgets draw with engine fonts without including this module. Kept as a
// distinct class so `class IGameFont;` forward declarations stay valid.
#include "ui_core/IUIFont.hpp"

class XR_NOVTABLE IGameFont : public IUIFont
{
public:
    ~IGameFont() override = default;
};
