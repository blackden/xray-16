#pragma once

// L2 `ui_core` (M3.5 #37): the immediate-mode property inspector the widgets fill for the
// "UI Debugger" tool. The engine implements it over ImGui (L3 `xrEngine/UIHost.cpp`), so
// ui_core neither links nor includes ImGui. Optional: widgets skip debug output when no
// inspector is installed (tests, MASTER_GOLD).

#include "xrCore/xr_types.h"
#include "xrCore/_vector2.h"

namespace xray::ui
{
class IUIDebugInspector
{
public:
    enum TreeFlags : u32
    {
        tree_none = 0,
        tree_selected = 1 << 0,
        tree_leaf = 1 << 1, // leaf bullet, no TreePop() needed
    };

    virtual ~IUIDebugInspector() = default;

    // Layout and text
    virtual bool CollapsingHeader(pcstr label) = 0;
    virtual void Separator() = 0;
    virtual void SameLine() = 0;
    virtual void Text(pcstr text) = 0;
    virtual void LabelText(pcstr label, pcstr text) = 0;
    virtual void BulletText(pcstr text) = 0;
    virtual void BeginDisabled(bool disabled = true) = 0;
    virtual void EndDisabled() = 0;
    virtual void SetItemTooltip(pcstr text) = 0;

    // Editors; true when the value changed (Button: clicked)
    virtual bool Button(pcstr label) = 0;
    virtual bool Checkbox(pcstr label, bool* value) = 0;
    virtual bool DragFloat(pcstr label, float* value, float speed = 1.0f, float min = 0.0f, float max = 0.0f) = 0;
    virtual bool DragFloat2(pcstr label, float* value) = 0;
    virtual bool DragFloat4(pcstr label, float* value, float speed, float min, float max) = 0;
    virtual bool DragInt(pcstr label, int* value, float speed = 1.0f, int min = 0, int max = 0) = 0;
    virtual bool DragInt2(pcstr label, int* value) = 0;
    virtual bool DragU32(pcstr label, u32* value) = 0;
    virtual bool ColorEdit4(pcstr label, float* rgba) = 0;
    virtual bool ColorEdit4(pcstr label, u32& argb) = 0;
    virtual bool Selector(pcstr label, int& current, const pcstr* items, int count) = 0;

    // Tree of windows
    virtual bool TreeNode(const void* id, u32 flags, pcstr text) = 0; // flags: TreeFlags
    virtual void TreePop() = 0;
    virtual bool IsItemClicked() = 0;
    virtual bool IsItemHovered() = 0; // also when disabled

    // Overlay drawing in screen pixels; `color` is the packed ImGui order (Fcolor::get_windows()).
    virtual void DrawRect(const Fvector2& lt, const Fvector2& rb, u32 color, bool foreground) = 0;
    virtual void DrawLine(const Fvector2& from, const Fvector2& to, u32 color, float thickness) = 0;
    virtual void DrawCircleFilled(const Fvector2& center, float radius, u32 color) = 0;
    virtual void DrawText(const Fvector2& pos, u32 color, pcstr text) = 0;
    [[nodiscard]] virtual Fvector2 CalcTextSize(pcstr text) = 0;
};
} // namespace xray::ui
