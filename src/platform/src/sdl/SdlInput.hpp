#pragma once

// Shared SDL3 keyboard / mouse / text-input used by `macos` and `linux`.

#include "platform/IInput.hpp"

#include <array>

struct SDL_Cursor;

namespace xray::platform::sdl
{
class SdlInput final : public IInput
{
public:
    SdlInput() = default;
    ~SdlInput() override;
    SdlInput(const SdlInput&) = delete;
    SdlInput& operator=(const SdlInput&) = delete;

    // Frees the cached system cursors; SdlPlatform calls it before SDL_Quit.
    void ReleaseCursors();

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
    bool SetSystemCursor(SystemCursor cursor) override;
    SystemCursor GetSystemCursor() const override { return m_cursor; }
    bool CaptureMouse(bool enabled) override;
    void SetMouseFocusClickthrough(bool enabled) override;

    void StartTextInput(IWindow& window) override;
    void StopTextInput(IWindow& window) override;
    bool IsTextInputActive(const IWindow& window) const override;
    bool SetTextInputArea(IWindow& window, int x, int y, int w, int h, int cursor) override;

private:
    static constexpr std::size_t cursor_count = static_cast<std::size_t>(SystemCursor::NotAllowed) + 1;
    std::array<SDL_Cursor*, cursor_count> m_cursors{};
    SystemCursor m_cursor{SystemCursor::Arrow};
};
} // namespace xray::platform::sdl
