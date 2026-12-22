#pragma once
#include "xrUICore/Windows/UIFrameWindow.h"

class CUIStatic;
class CUIFrameLineWnd;

class CUIButtonHint final : public CUIFrameWindow
{
    CUIWindow* m_ownerWnd{};

    CUIStatic* m_text;
    CUIFrameLineWnd* m_border{};

    bool m_enabledOnFrame{};

public:
    CUIButtonHint();

    CUIWindow* Owner() const { return m_ownerWnd; }
    void Discard() { m_ownerWnd = nullptr; }
    void OnRender();
    void Draw_() { m_enabledOnFrame = true; }
    void SetHintText(CUIWindow* w, LPCSTR text);

    pcstr GetDebugType() override { return "CUIButtonHint"; }
};

extern CUIButtonHint* g_btnHint;
extern CUIButtonHint* g_statHint;
