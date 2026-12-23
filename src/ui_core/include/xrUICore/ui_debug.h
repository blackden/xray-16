#pragma once

#include "ui_core/IUICore.hpp"
#include "xrCommon/xr_string.h"
#include "xrCommon/xr_vector.h"

struct CUIDebugState;

class XR_NOVTABLE CUIDebuggable
{
public:
    virtual ~CUIDebuggable();

    void RegisterDebuggable();
    void UnregisterDebuggable();

    [[nodiscard]]
    virtual pcstr GetDebugType() = 0;

    virtual bool FillDebugTree(const CUIDebugState& debugState) = 0;
    virtual void FillDebugInfo() = 0;
};

inline pcstr CUIDebuggable::GetDebugType()
{
    return "CUIDebuggable";
}

struct CUIDebuggerSettings
{
    struct Colors
    {
        // Just a window
        u32 normal;
        // Just a window hovered by in-game cursor
        u32 normalHovered;
        // Any window that is hovered in the ImGui UI Debugger window
        u32 examined;
        // Window selected in the focus system
        u32 focused;
        // Window that is currently valuable in the focus system
        u32 focusableValuable;
        // Valuable window hovered by in-game cursor
        u32 focusableValuableHovered;
        // Window that is currently non-valuable in the focus system
        u32 focusableNonValuable;
        // Non-valuable window hovered by in-game cursor
        u32 focusableNonValuableHovered;
        // The color of the arrow being drawn when examining the focus system
        u32 directionArrow;
        // The color of the text being drawn when examining the focus system
        u32 directionText;
    } colors;

    bool drawWndRects;
    bool coloredRects;
};

struct CUIDebugState
{
    CUIDebuggable* selected{};
    mutable CUIDebuggable* newSelected{};
    mutable CUIDebuggable* examined{};

    CUIDebuggerSettings settings;

    void select(CUIDebuggable* debuggable) const
    {
        if (selected == debuggable)
            newSelected = nullptr;
        else
            newSelected = debuggable;
    }
};

// UI debugger state of L2 `ui_core` (M3.5 #37): registered root windows, selection and display
// settings. The engine shows it in its developer tools (L3 `xrEngine/UIHost.cpp`, an ImGui
// `devtools::DevTool`) after UICore attaches it through UIEngineHooks::AttachDebugger().
class CUIDebugger final : public xray::ui::UIResetListener
{
    xr_vector<CUIDebuggable*> m_root_windows;
    CUIDebugState m_state;
    bool m_attached{};

public:
    CUIDebugger();
    ~CUIDebugger() override;

    void Register(CUIDebuggable* debuggable);
    void Unregister(CUIDebuggable* debuggable);

    // Hands the debugger to / takes it back from the engine tools (UICore lifetime).
    void Attach();
    void Detach();

    [[nodiscard]]
    CUIDebuggable* GetSelected() const
    {
        return m_state.selected;
    }
    void SetSelected(CUIDebuggable* debuggable);

    [[nodiscard]]
    bool ShouldDrawRects() const
    {
        return m_state.settings.drawWndRects;
    }

    void OnUIReset() override;

    // For the engine tool window.
    [[nodiscard]] const xr_vector<CUIDebuggable*>& RootWindows() const { return m_root_windows; }
    [[nodiscard]] CUIDebugState& State() { return m_state; }
    // Applies the pending selection after the tree was filled.
    void CommitSelection();

    void ResetSettings();
    void ApplySetting(pcstr line);
    // Appends the settings as "Key=Value\n" lines.
    void SaveSettings(xr_string& out) const;
    [[nodiscard]] size_t EstimateSettingsSize() const;
};
