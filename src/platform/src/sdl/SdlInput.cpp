#include "sdl/SdlInput.hpp"
#include "platform/IWindow.hpp"

#include <SDL3/SDL.h>

namespace xray::platform::sdl
{
namespace
{
SDL_Window* sdl_window(const IWindow& window)
{
    return static_cast<SDL_Window*>(window.GetNativeHandle());
}

std::uint32_t to_mouse_mask(SDL_MouseButtonFlags flags)
{
    std::uint32_t mask = 0;
    if (flags & SDL_BUTTON_LMASK)
        mask |= MouseLeft;
    if (flags & SDL_BUTTON_MMASK)
        mask |= MouseMiddle;
    if (flags & SDL_BUTTON_RMASK)
        mask |= MouseRight;
    if (flags & SDL_BUTTON_X1MASK)
        mask |= MouseX1;
    if (flags & SDL_BUTTON_X2MASK)
        mask |= MouseX2;
    return mask;
}
} // namespace

const bool* SdlInput::GetKeyboardState(int* numkeys) const
{
    return SDL_GetKeyboardState(numkeys);
}

std::uint16_t SdlInput::GetModState() const
{
    return SDL_GetModState();
}

std::uint32_t SdlInput::GetKeyFromScancode(int scancode) const
{
    // key_event = false: the unshifted key of the current layout (SDL2 semantics).
    return SDL_GetKeyFromScancode(static_cast<SDL_Scancode>(scancode), SDL_KMOD_NONE, false);
}

int SdlInput::GetScancodeFromKey(std::uint32_t keycode) const
{
    return SDL_GetScancodeFromKey(keycode, nullptr);
}

const char* SdlInput::GetScancodeName(int scancode) const
{
    return SDL_GetScancodeName(static_cast<SDL_Scancode>(scancode));
}

const char* SdlInput::GetKeyName(std::uint32_t keycode) const
{
    return SDL_GetKeyName(keycode);
}

std::uint32_t SdlInput::GetMouseState(float* x, float* y) const
{
    return to_mouse_mask(SDL_GetMouseState(x, y));
}

bool SdlInput::SetRelativeMouseMode(IWindow& window, bool enabled)
{
    return SDL_SetWindowRelativeMouseMode(sdl_window(window), enabled);
}

bool SdlInput::GetRelativeMouseMode(const IWindow& window) const
{
    return SDL_GetWindowRelativeMouseMode(sdl_window(window));
}

void SdlInput::WarpMouse(IWindow& window, float x, float y)
{
    SDL_WarpMouseInWindow(sdl_window(window), x, y);
}

void SdlInput::ShowCursor(bool show)
{
    if (show)
        SDL_ShowCursor();
    else
        SDL_HideCursor();
}

bool SdlInput::IsCursorVisible() const
{
    return SDL_CursorVisible();
}

void SdlInput::StartTextInput(IWindow& window)
{
    SDL_StartTextInput(sdl_window(window));
}

void SdlInput::StopTextInput(IWindow& window)
{
    SDL_StopTextInput(sdl_window(window));
}

bool SdlInput::IsTextInputActive(const IWindow& window) const
{
    return SDL_TextInputActive(sdl_window(window));
}
} // namespace xray::platform::sdl
