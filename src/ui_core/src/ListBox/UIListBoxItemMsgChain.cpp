#include "pch.hpp"
#include "ListBox/UIListBoxItemMsgChain.h"

bool CUIListBoxItemMsgChain::OnMouseDown(int mouse_btn)
{
    inherited::OnMouseDown(mouse_btn);
    return false;
}
