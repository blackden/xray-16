#pragma once

// L2 `devtools` (M3.6 #38): ImGui widgets and key / cursor maps shared by the dev tools.
// Ported from `xrEngine/editor_helper.h`: no SDL (scancodes are the SDL3 / USB-HID values from
// `platform/InputCodes.hpp`), no engine action bindings (callers pass the shortcut text).

#include "core/xrCore.h"
#include "platform/IInput.hpp"
#include "platform/InputCodes.hpp"

#include <imgui.h>

#include <iterator>
#include <utility>

namespace xray::imgui
{
struct ScopeID final : Noncopyable
{
    template <typename... Args> explicit ScopeID(Args... args) { ImGui::PushID(std::forward<Args>(args)...); }

    ~ScopeID() { ImGui::PopID(); }
};

struct combo_raii
{
    ~combo_raii() { ImGui::EndCombo(); }
};

// Uses the previous item ID in the ID stack for the storage ID to allow
// the same ID for multiple items without causing ID conflicts.
bool CascadingCollapsingHeader(const char* label, ImGuiTreeNodeFlags flags = 0);

void ItemHelp(const char* desc, bool use_separate_marker = true, bool on_same_line = true);

// `shortcut`: binding text resolved by the caller (L3 `GetActionBinding(kCONSOLE)`), may be nullptr.
bool MenuItemWithShortcut(const char* label, const char* shortcut, const char* desc = nullptr, bool selected = false);

template <typename T>
bool Selector(const char* label, T& current_item, const char* const items[], const int items_count,
              const char* desc = nullptr, const bool use_separate_help_marker = true)
{
    VERIFY2(items, "There's no point in using Selector without text items.");
    int selected = static_cast<int>(current_item);
    clamp(selected, 0, items_count - 1);
    bool result = ImGui::SliderInt(label, &selected, 0, items_count - 1, items ? items[selected] : "%d",
                                   ImGuiSliderFlags_NoInput);
    if (result)
        current_item = static_cast<T>(selected);
    if (items_count == 2 && ImGui::IsItemDeactivated() && !ImGui::IsItemDeactivatedAfterEdit())
    {
        current_item = static_cast<T>(!selected);
        result = true;
    }
    if (desc)
        ItemHelp(desc, use_separate_help_marker);
    return result;
}

bool InputText(const char* label, shared_str& value);

bool ColorEdit4(const char* label, u32& color, ImGuiColorEditFlags flags = 0);

// Engine key (SDL3 scancode or XR_CONTROLLER_BUTTON_*) -> ImGuiKey; ImGuiKey_None when unmapped.
ImGuiKey XrKeyToImGuiKey(int key);
inline ImGuiKey xr_key_to_imgui_key(int key)
{
    return XrKeyToImGuiKey(key);
}

// Modifier carried by a scancode (ImGuiMod_Ctrl / Shift / Alt / Super), ImGuiKey_None otherwise.
ImGuiKey XrKeyToImGuiMod(int key);

// Engine mouse button (MOUSE_1..MOUSE_5) -> ImGuiMouseButton index, -1 when not a mouse button.
int XrMouseToImGuiButton(int key);

// ImGuiMouseCursor -> L1 system cursor. false: hide the OS cursor (ImGuiMouseCursor_None).
// ImGuiMouseCursor_Hand has no L1 equivalent and maps to Arrow.
bool ImGuiCursorToSystemCursor(ImGuiMouseCursor cursor, platform::SystemCursor& out);
} // namespace xray::imgui
