#pragma once

// UI event callback record of L2 `ui_core` (M3.5 #37). C++ only: script (Lua) callbacks extend it
// in L4 (`xrGame/ui/UIScriptWnd.cpp`, SScriptCallbackInfo).

#include "xrCore/fastdelegate.h"
#include "xrCore/xrstring.h"

class CUIWindow;
struct SCallbackInfo
{
    fastdelegate::FastDelegate2<CUIWindow*, void*, void> m_cpp_callback;
    CUIWindow* m_control_ptr;
    shared_str m_control_name;
    s16 m_event;
    SCallbackInfo() : m_control_ptr(NULL), m_event(-1) {};
    virtual ~SCallbackInfo() = default;
};

struct event_comparer
{
    CUIWindow* pWnd;
    s16 evt;

    event_comparer(CUIWindow* w, s16 e) : pWnd(w), evt(e) {}
    bool operator()(SCallbackInfo* i);
};
