#pragma once

// L1 `platform`: engine key codes beyond the SDL3 scancode range (M3.5 #37).
// Keyboard keys are SDL3 scancodes (0..511); mouse buttons, controller buttons and controller
// axes follow them in one `int dik` space shared by the input system, key bindings and UI.
// Pure data (+ xrCore vectors): no SDL include, so L2 services (ui_core) can name the codes.
// xrEngine/xr_input.h static_asserts these values against SDL.

#include "xrCore/_vector2.h"

#include <type_traits>
#include <utility>

namespace xray::platform::scancode
{
// The SDL3 scancodes the UI needs by name (values of SDL_Scancode).
constexpr int unknown = 0;
constexpr int return_key = 40;
constexpr int escape = 41;
constexpr int tab = 43;
constexpr int grave = 53;
constexpr int kp_enter = 88;
} // namespace xray::platform::scancode

enum EMouseButton
{
    MOUSE_INVALID = 512, // SDL_SCANCODE_COUNT (checked in xrEngine/xr_input.h)
    MOUSE_1,             // Left
    MOUSE_2,             // Right
    MOUSE_3,             // Middle
    MOUSE_4,             // X1
    MOUSE_5,             // X2
    MOUSE_MAX,
    MOUSE_COUNT = MOUSE_MAX - MOUSE_INVALID - 1
};

enum EControllerButton
{
    XR_CONTROLLER_BUTTON_INVALID = MOUSE_MAX,
    // Order == SDL_GamepadButton (SDL3 SOUTH/EAST/WEST/NORTH == Xbox A/B/X/Y).
    XR_CONTROLLER_BUTTON_A,
    XR_CONTROLLER_BUTTON_B,
    XR_CONTROLLER_BUTTON_X,
    XR_CONTROLLER_BUTTON_Y,
    XR_CONTROLLER_BUTTON_BACK,
    XR_CONTROLLER_BUTTON_GUIDE,
    XR_CONTROLLER_BUTTON_START,
    XR_CONTROLLER_BUTTON_LEFTSTICK,
    XR_CONTROLLER_BUTTON_RIGHTSTICK,
    XR_CONTROLLER_BUTTON_LEFTSHOULDER,
    XR_CONTROLLER_BUTTON_RIGHTSHOULDER,
    XR_CONTROLLER_BUTTON_DPAD_UP,
    XR_CONTROLLER_BUTTON_DPAD_DOWN,
    XR_CONTROLLER_BUTTON_DPAD_LEFT,
    XR_CONTROLLER_BUTTON_DPAD_RIGHT,
    XR_CONTROLLER_BUTTON_MISC1, /* Xbox Series X share button, PS5 microphone button, Nintendo Switch Pro capture button
                                 */
    XR_CONTROLLER_BUTTON_PADDLE1,  /* Xbox Elite paddle P1 */
    XR_CONTROLLER_BUTTON_PADDLE2,  /* Xbox Elite paddle P3 */
    XR_CONTROLLER_BUTTON_PADDLE3,  /* Xbox Elite paddle P2 */
    XR_CONTROLLER_BUTTON_PADDLE4,  /* Xbox Elite paddle P4 */
    XR_CONTROLLER_BUTTON_TOUCHPAD, /* PS4/PS5 touchpad button */
    XR_CONTROLLER_BUTTON_MAX,
    XR_CONTROLLER_BUTTON_COUNT = XR_CONTROLLER_BUTTON_MAX - XR_CONTROLLER_BUTTON_INVALID - 1
};

// SDL has separate axes for X and Y, we don't. Except trigger. Trigger should be separated.
enum EControllerAxis
{
    XR_CONTROLLER_AXIS_INVALID = XR_CONTROLLER_BUTTON_MAX,
    XR_CONTROLLER_AXIS_LEFT,
    XR_CONTROLLER_AXIS_RIGHT,
    XR_CONTROLLER_AXIS_TRIGGER_LEFT,
    XR_CONTROLLER_AXIS_TRIGGER_RIGHT,
    XR_CONTROLLER_AXIS_MAX,
    XR_CONTROLLER_AXIS_COUNT = XR_CONTROLLER_AXIS_MAX - XR_CONTROLLER_AXIS_INVALID - 1
};

// One controller stick / trigger reading (shared by CInput and UI navigation).
struct ControllerAxisState
{
    union
    {
        Fvector2 xy;
        struct
        {
            float x, y;
        };
    };
    float magnitude;

    ControllerAxisState() = default;

    constexpr ControllerAxisState(const float v) : xy{v, v}, magnitude{v} {}

    constexpr ControllerAxisState(const float x, const float y, const float mag) : xy{x, y}, magnitude{mag} {}

    constexpr ControllerAxisState(const Fvector2& vec, const float mag) : xy{vec}, magnitude{mag} {}

    constexpr ControllerAxisState(Fvector2&& vec, const float mag) : xy{std::move(vec)}, magnitude{mag} {}

    ControllerAxisState(const float x, const float y) : ControllerAxisState(Fvector2{x, y}) {}

    ControllerAxisState(const Fvector2& vec) : xy{vec}, magnitude{vec.magnitude()} {}
};

// Make sure it fits the C++ standard requirements on unions and we can use default constructor
static_assert(std::is_trivial_v<ControllerAxisState>);
