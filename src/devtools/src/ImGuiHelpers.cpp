#include "devtools/ImGuiHelpers.hpp"

#include <imgui_internal.h>

namespace xray::imgui
{
namespace
{
// SDL3 scancodes == USB-HID keyboard usage IDs (stable ABI values, no SDL include in L2).
namespace sc
{
constexpr int a = 4, z = 29;
constexpr int n1 = 30, n0 = 39;
constexpr int enter = 40, escape = 41, backspace = 42, tab = 43, space = 44;
constexpr int minus = 45, equals = 46, lbracket = 47, rbracket = 48, backslash = 49;
constexpr int semicolon = 51, apostrophe = 52, grave = 53, comma = 54, period = 55, slash = 56;
constexpr int capslock = 57, f1 = 58, f12 = 69;
constexpr int printscreen = 70, scrolllock = 71, pause = 72, insert = 73, home = 74, pageup = 75;
constexpr int del = 76, end = 77, pagedown = 78, right = 79, left = 80, down = 81, up = 82;
constexpr int numlock = 83, kp_divide = 84, kp_multiply = 85, kp_minus = 86, kp_plus = 87, kp_enter = 88;
constexpr int kp_1 = 89, kp_9 = 97, kp_0 = 98, kp_period = 99;
constexpr int non_us_backslash = 100, application = 101, kp_equals = 103, f13 = 104, f24 = 115;
constexpr int lctrl = 224, lshift = 225, lalt = 226, lgui = 227, rctrl = 228, rshift = 229, ralt = 230, rgui = 231;
} // namespace sc
static_assert(sc::escape == xray::platform::scancode::escape && sc::tab == xray::platform::scancode::tab &&
              sc::grave == xray::platform::scancode::grave && sc::kp_enter == xray::platform::scancode::kp_enter);
} // namespace

bool CascadingCollapsingHeader(const char* label, ImGuiTreeNodeFlags flags)
{
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (window->SkipItems)
        return false;
    // Storage ID seeded by the previous ID-stack entry (the parent scope), so the same label
    // under different parents keeps separate open/closed state without an ID conflict.
    ImGuiID seed = 0;
    if (window->IDStack.size() > 1)
        seed = *(window->IDStack.end() - 2);
    else
        seed = window->GetID("CascadingCollapsingHeader");

    const ImGuiID storage_id = ImHashStr(label, 0, seed);
#ifndef IMGUI_DISABLE_DEBUG_TOOLS
    ImGuiContext& g = *window->Ctx;
    if (g.DebugHookIdInfoId == storage_id)
        ImGui::DebugHookIdInfo(storage_id, ImGuiDataType_String, label, nullptr);
#endif
    ImGui::SetNextItemStorageID(storage_id);
    return ImGui::CollapsingHeader(label, flags);
}

void ItemHelp(const char* desc, bool use_separate_marker, bool on_same_line)
{
    if (use_separate_marker)
    {
        if (on_same_line)
            ImGui::SameLine();
        ImGui::TextDisabled("(?)");
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
    {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 35.0f);
        ImGui::TextUnformatted(desc);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

bool MenuItemWithShortcut(const char* label, const char* shortcut, const char* desc, bool selected)
{
    const bool result = ImGui::MenuItem(label, shortcut, selected);
    if (desc)
        ItemHelp(desc);
    return result;
}

bool InputText(const char* label, shared_str& value)
{
    string_path temp;
    xr_strcpy(temp, value.empty() ? "" : value.c_str());
    if (ImGui::InputText(label, temp, std::size(temp)))
    {
        value = temp;
        return true;
    }
    return false;
}

bool ColorEdit4(const char* label, u32& color, ImGuiColorEditFlags flags)
{
    Fcolor value;
    value.set(color);
    if (ImGui::ColorEdit4(label, reinterpret_cast<float*>(&value), flags))
    {
        color = value.get();
        return true;
    }
    return false;
}

ImGuiKey XrKeyToImGuiKey(int key)
{
    if (key >= sc::a && key <= sc::z)
        return static_cast<ImGuiKey>(ImGuiKey_A + (key - sc::a));
    if (key >= sc::n1 && key < sc::n0) // 1..9
        return static_cast<ImGuiKey>(ImGuiKey_1 + (key - sc::n1));
    if (key >= sc::f1 && key <= sc::f12)
        return static_cast<ImGuiKey>(ImGuiKey_F1 + (key - sc::f1));
    if (key >= sc::f13 && key <= sc::f24)
        return static_cast<ImGuiKey>(ImGuiKey_F13 + (key - sc::f13));
    if (key >= sc::kp_1 && key <= sc::kp_9)
        return static_cast<ImGuiKey>(ImGuiKey_Keypad1 + (key - sc::kp_1));

    switch (key)
    {
    case sc::n0:
        return ImGuiKey_0;
    case sc::enter:
        return ImGuiKey_Enter;
    case sc::escape:
        return ImGuiKey_Escape;
    case sc::backspace:
        return ImGuiKey_Backspace;
    case sc::tab:
        return ImGuiKey_Tab;
    case sc::space:
        return ImGuiKey_Space;
    case sc::minus:
        return ImGuiKey_Minus;
    case sc::equals:
        return ImGuiKey_Equal;
    case sc::lbracket:
        return ImGuiKey_LeftBracket;
    case sc::rbracket:
        return ImGuiKey_RightBracket;
    case sc::backslash:
        return ImGuiKey_Backslash;
    case sc::semicolon:
        return ImGuiKey_Semicolon;
    case sc::apostrophe:
        return ImGuiKey_Apostrophe;
    case sc::grave:
        return ImGuiKey_GraveAccent;
    case sc::comma:
        return ImGuiKey_Comma;
    case sc::period:
        return ImGuiKey_Period;
    case sc::slash:
        return ImGuiKey_Slash;
    case sc::capslock:
        return ImGuiKey_CapsLock;
    case sc::printscreen:
        return ImGuiKey_PrintScreen;
    case sc::scrolllock:
        return ImGuiKey_ScrollLock;
    case sc::pause:
        return ImGuiKey_Pause;
    case sc::insert:
        return ImGuiKey_Insert;
    case sc::home:
        return ImGuiKey_Home;
    case sc::pageup:
        return ImGuiKey_PageUp;
    case sc::del:
        return ImGuiKey_Delete;
    case sc::end:
        return ImGuiKey_End;
    case sc::pagedown:
        return ImGuiKey_PageDown;
    case sc::right:
        return ImGuiKey_RightArrow;
    case sc::left:
        return ImGuiKey_LeftArrow;
    case sc::down:
        return ImGuiKey_DownArrow;
    case sc::up:
        return ImGuiKey_UpArrow;
    case sc::numlock:
        return ImGuiKey_NumLock;
    case sc::kp_divide:
        return ImGuiKey_KeypadDivide;
    case sc::kp_multiply:
        return ImGuiKey_KeypadMultiply;
    case sc::kp_minus:
        return ImGuiKey_KeypadSubtract;
    case sc::kp_plus:
        return ImGuiKey_KeypadAdd;
    case sc::kp_enter:
        return ImGuiKey_KeypadEnter;
    case sc::kp_0:
        return ImGuiKey_Keypad0;
    case sc::kp_period:
        return ImGuiKey_KeypadDecimal;
    case sc::non_us_backslash:
        return ImGuiKey_Oem102;
    case sc::application:
        return ImGuiKey_Menu;
    case sc::kp_equals:
        return ImGuiKey_KeypadEqual;
    case sc::lctrl:
        return ImGuiKey_LeftCtrl;
    case sc::lshift:
        return ImGuiKey_LeftShift;
    case sc::lalt:
        return ImGuiKey_LeftAlt;
    case sc::lgui:
        return ImGuiKey_LeftSuper;
    case sc::rctrl:
        return ImGuiKey_RightCtrl;
    case sc::rshift:
        return ImGuiKey_RightShift;
    case sc::ralt:
        return ImGuiKey_RightAlt;
    case sc::rgui:
        return ImGuiKey_RightSuper;

    case XR_CONTROLLER_BUTTON_A:
        return ImGuiKey_GamepadFaceDown;
    case XR_CONTROLLER_BUTTON_B:
        return ImGuiKey_GamepadFaceRight;
    case XR_CONTROLLER_BUTTON_X:
        return ImGuiKey_GamepadFaceLeft;
    case XR_CONTROLLER_BUTTON_Y:
        return ImGuiKey_GamepadFaceUp;
    case XR_CONTROLLER_BUTTON_BACK:
        return ImGuiKey_GamepadBack;
    case XR_CONTROLLER_BUTTON_START:
        return ImGuiKey_GamepadStart;
    case XR_CONTROLLER_BUTTON_LEFTSTICK:
        return ImGuiKey_GamepadL3;
    case XR_CONTROLLER_BUTTON_RIGHTSTICK:
        return ImGuiKey_GamepadR3;
    case XR_CONTROLLER_BUTTON_LEFTSHOULDER:
        return ImGuiKey_GamepadL1;
    case XR_CONTROLLER_BUTTON_RIGHTSHOULDER:
        return ImGuiKey_GamepadR1;
    case XR_CONTROLLER_BUTTON_DPAD_UP:
        return ImGuiKey_GamepadDpadUp;
    case XR_CONTROLLER_BUTTON_DPAD_DOWN:
        return ImGuiKey_GamepadDpadDown;
    case XR_CONTROLLER_BUTTON_DPAD_LEFT:
        return ImGuiKey_GamepadDpadLeft;
    case XR_CONTROLLER_BUTTON_DPAD_RIGHT:
        return ImGuiKey_GamepadDpadRight;
    default:
        return ImGuiKey_None;
    }
}

ImGuiKey XrKeyToImGuiMod(int key)
{
    switch (key)
    {
    case sc::lctrl:
    case sc::rctrl:
        return ImGuiMod_Ctrl;
    case sc::lshift:
    case sc::rshift:
        return ImGuiMod_Shift;
    case sc::lalt:
    case sc::ralt:
        return ImGuiMod_Alt;
    case sc::lgui:
    case sc::rgui:
        return ImGuiMod_Super;
    default:
        return ImGuiKey_None;
    }
}

int XrMouseToImGuiButton(int key)
{
    // MOUSE_1 left, MOUSE_2 right, MOUSE_3 middle == ImGuiMouseButton_Left / Right / Middle.
    if (key > MOUSE_INVALID && key < MOUSE_MAX)
        return key - (MOUSE_INVALID + 1);
    return -1;
}

bool ImGuiCursorToSystemCursor(ImGuiMouseCursor cursor, platform::SystemCursor& out)
{
    using platform::SystemCursor;
    switch (cursor)
    {
    case ImGuiMouseCursor_None:
        return false;
    case ImGuiMouseCursor_TextInput:
        out = SystemCursor::TextInput;
        break;
    case ImGuiMouseCursor_ResizeAll:
        out = SystemCursor::ResizeAll;
        break;
    case ImGuiMouseCursor_ResizeNS:
        out = SystemCursor::ResizeNS;
        break;
    case ImGuiMouseCursor_ResizeEW:
        out = SystemCursor::ResizeEW;
        break;
    case ImGuiMouseCursor_ResizeNESW:
        out = SystemCursor::ResizeNESW;
        break;
    case ImGuiMouseCursor_ResizeNWSE:
        out = SystemCursor::ResizeNWSE;
        break;
    case ImGuiMouseCursor_Wait:
        out = SystemCursor::Wait;
        break;
    case ImGuiMouseCursor_Progress:
        out = SystemCursor::Progress;
        break;
    case ImGuiMouseCursor_NotAllowed:
        out = SystemCursor::NotAllowed;
        break;
    case ImGuiMouseCursor_Arrow:
    case ImGuiMouseCursor_Hand:
    default:
        out = SystemCursor::Arrow;
        break;
    }
    return true;
}
} // namespace xray::imgui
