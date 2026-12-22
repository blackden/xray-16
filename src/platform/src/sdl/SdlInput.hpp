#pragma once

// Shared SDL3 keyboard / mouse / text-input used by `macos` and `linux`.

#include "platform/IInput.hpp"

namespace xray::platform::sdl
{
class SdlInput final : public IInput
{
public:
    const bool* GetKeyboardState(int* numkeys) const override;
    std::uint16_t GetModState() const override;
    std::uint32_t GetKeyFromScancode(int scancode) const override;
    int GetScancodeFromKey(std::uint32_t keycode) const override;
    const char* GetScancodeName(int scancode) const override;
    const char* GetKeyName(std::uint32_t keycode) const override;

    std::uint32_t GetMouseState(float* x, float* y) const override;
    bool SetRelativeMouseMode(IWindow& window, bool enabled) override;
    bool GetRelativeMouseMode(const IWindow& window) const override;
    void WarpMouse(IWindow& window, float x, float y) override;
    void ShowCursor(bool show) override;
    bool IsCursorVisible() const override;

    void StartTextInput(IWindow& window) override;
    void StopTextInput(IWindow& window) override;
    bool IsTextInputActive(const IWindow& window) const override;
};
} // namespace xray::platform::sdl
