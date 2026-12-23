#pragma once

// L1 `platform`: keyboard / mouse / text-input state (M2.4 #26).
// Scancodes and keycodes are SDL3 values (`SDL_Scancode`, `SDL_Keycode`); the
// engine key tables (xr_level_controller) already use them. `null` reports an
// empty keyboard and ignores every request.

#include <cstdint>

namespace xray::platform
{
class IWindow;

enum MouseButton : std::uint32_t
{
    MouseLeft = 1u << 0,
    MouseMiddle = 1u << 1,
    MouseRight = 1u << 2,
    MouseX1 = 1u << 3,
    MouseX2 = 1u << 4,
};

class IInput
{
public:
    virtual ~IInput() = default;

    // `numkeys` receives the array size; entries are indexed by scancode.
    virtual const bool* GetKeyboardState(int* numkeys) const = 0;
    virtual std::uint16_t GetModState() const = 0; // `SDL_Keymod`
    virtual std::uint32_t GetKeyFromScancode(int scancode) const = 0;
    virtual int GetScancodeFromKey(std::uint32_t keycode) const = 0;
    virtual const char* GetScancodeName(int scancode) const = 0;
    virtual const char* GetKeyName(std::uint32_t keycode) const = 0;

    // Mouse position in window logical coordinates; returns `MouseButton` mask.
    virtual std::uint32_t GetMouseState(float* x, float* y) const = 0;
    virtual bool SetRelativeMouseMode(IWindow& window, bool enabled) = 0;
    virtual bool GetRelativeMouseMode(const IWindow& window) const = 0;
    virtual void WarpMouse(IWindow& window, float x, float y) = 0;
    virtual void ShowCursor(bool show) = 0;
    virtual bool IsCursorVisible() const = 0;

    virtual void StartTextInput(IWindow& window) = 0;
    virtual void StopTextInput(IWindow& window) = 0;
    virtual bool IsTextInputActive(const IWindow& window) const = 0;
};
} // namespace xray::platform
