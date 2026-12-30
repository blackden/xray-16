#include "stdafx.h"
#pragma hdrstop

#include "xr_input.h"
#include "DevToolsHost.h"
#include "IInputReceiver.h"
#include "GameFont.h"
#include "XR_IOConsole.h"
#include "xrEngine/SdlEventStorm.hpp"

#include "platform/DisplayMath.hpp"
#include "platform/TextInput.hpp"

#include <imgui.h>

#include <chrono>

class DummyReceiver : public IInputReceiver
{
public:
    void IR_OnKeyboardPress(int dik) override
    {
        switch (GetBindedAction(dik))
        {
        case kQUIT:
            if (xray::engine::GetConsole())
                xray::engine::GetConsole()->Execute("main_menu");
            return;

        case kCONSOLE:
            if (xray::engine::GetConsole())
                xray::engine::GetConsole()->Show();
            return;

        case kEDITOR:
            if (xray::engine::GetDevice().b_is_Ready)
                xray::engine::GetDevice().editor().SwitchToNextState();
            return;
        }
    }
} dummyController;

float psMouseSens = 1.f;
float psMouseSensScale = 1.f;
Flags32 psMouseInvert = {};

float psControllerStickSensX = 0.12f;
float psControllerStickSensY = 0.16f;
float psControllerStickSensScale = 1.f;
float psControllerStickInnerDeadZone = 0.15f;
float psControllerStickOuterDeadZone = 0.96f;
float psControllerStickAngularDeadZone = 0.95f;
float psControllerSensorSens = 0.5f;
float psControllerSensorDeadZone = 0.005f;
Flags32 psControllerFlags = {ControllerEnableSensors};

float psControllerCursorAutohideTime = 1.5f;

static bool AltF4Pressed = false;

// Max events per frame
constexpr size_t MAX_KEYBOARD_EVENTS = 64;
constexpr size_t MAX_MOUSE_EVENTS = 256;
constexpr size_t MAX_CONTROLLER_EVENTS = 256;
constexpr int MAX_EVENT_BATCHES = 64;

namespace
{
// L1 `platform` input bound to the main window; empty before Device::Initialize
// created the window (CInput is constructed earlier, in a task).
struct MainWindowInput
{
    xray::platform::IInput* input{};
    xray::platform::IWindow* window{};

    explicit operator bool() const { return input && window; }
    xray::platform::IInput* operator->() const { return input; }
};

MainWindowInput PlatformInput()
{
    const CRenderDevice& device = xray::engine::GetDevice();
    const auto platform = device.GetPlatform();
    const auto window = device.GetWindow();
    if (!platform || !window)
        return {};
    return {&platform->GetInput(), window};
}
} // namespace

CInput::CInput(const bool exclusive)
{
    ZoneScoped;

    exclusiveInput = exclusive;

    Log("Starting INPUT device...");

    mouseState.reset();
    keyboardState.reset();

    //===================== Dummy pack
    iCapture(&dummyController);

    xray::engine::GetDevice().seqAppActivate.Add(this);
    xray::engine::GetDevice().seqAppDeactivate.Add(this, REG_PRIORITY_HIGH);
    xray::engine::GetDevice().seqFrame.Add(this, REG_PRIORITY_HIGH);

    if (SDL_WasInit(SDL_INIT_VIDEO))
    {
        SDL_SetHint(SDL_HINT_WINDOWS_CLOSE_ON_ALT_F4, "0"); // We need to handle it manually

        // SDL3 renamed the system cursors (ARROW→DEFAULT, IBEAM→TEXT, HAND→POINTER, ...);
        // the enum stays dense, so create all of them.
        for (int i = 0; i < SDL_SYSTEM_CURSOR_COUNT; ++i)
            mouseCursors[i] = SDL_CreateSystemCursor(static_cast<SDL_SystemCursor>(i));
    }

    if (SDL_WasInit(SDL_INIT_GAMEPAD))
    {
        int gamepadCount = 0;
        SDL_JoystickID* gamepads = SDL_GetGamepads(&gamepadCount);
        for (int i = 0; gamepads && i < gamepadCount; ++i)
            OpenController(gamepads[i]);
        SDL_free(gamepads);
    }
}

CInput::~CInput()
{
    ZoneScoped;

    GrabInput(false);

    for (auto& controller : controllers)
    {
        if (controller)
            SDL_CloseGamepad(controller);
    }

    for (auto& cursor : mouseCursors)
    {
        if (cursor)
        {
            SDL_DestroyCursor(cursor);
            cursor = nullptr;
        }
    }
    lastCursor = nullptr;

    xray::engine::GetDevice().seqFrame.Remove(this);
    xray::engine::GetDevice().seqAppDeactivate.Remove(this);
    xray::engine::GetDevice().seqAppActivate.Remove(this);
}

void CInput::OpenController(SDL_JoystickID id)
{
    if (!SDL_IsGamepad(id))
        return;

    const auto controller = SDL_OpenGamepad(id);
    if (!controller)
        return;

    if (currentInputType == Controller && psControllerFlags.test(ControllerEnableSensors))
        SDL_SetGamepadSensorEnabled(controller, SDL_SENSOR_GYRO, true);

    controllers.emplace_back(controller);
}

//-----------------------------------------------------------------------

void CInput::DumpStatistics(IGameFont& font, IPerformanceAlert* alert)
{
    font.OutNext("*** INPUT:    %2.2fms", GetStats().FrameTime.result);
}

void CInput::SetCurrentInputType(InputType type)
{
    if (currentInputType == type)
        return;

    currentInputType = type;

    switch (type)
    {
    case KeyboardMouse:
        controllerState.id = -1;
        if (psControllerFlags.test(ControllerEnableSensors))
        {
            for (auto controller : controllers)
                SDL_SetGamepadSensorEnabled(controller, SDL_SENSOR_GYRO, false);
        }
        break;

    case Controller:
        if (psControllerFlags.test(ControllerEnableSensors))
        {
            for (auto controller : controllers)
                SDL_SetGamepadSensorEnabled(controller, SDL_SENSOR_GYRO, true);
        }
        break;
    }
    // Always flush it. On the first controller invocation,
    // prefer to receive sensor updates "from scratch",
    // on the next frame.
    if (SDL_WasInit(SDL_INIT_GAMEPAD))
        SDL_FlushEvent(SDL_EVENT_GAMEPAD_SENSOR_UPDATE);
}

void CInput::MouseUpdate()
{
    ZoneScoped;

    // Mouse2 is a middle button in SDL,
    // but in X-Ray this is a right button
    constexpr int RemapIdx[] = {0, 2, 1, 3, 4};
    constexpr int IdxToKey[] = {MOUSE_1, MOUSE_2, MOUSE_3, MOUSE_4, MOUSE_5};
    static_assert(std::size(RemapIdx) == COUNT_MOUSE_BUTTONS);
    static_assert(std::size(IdxToKey) == COUNT_MOUSE_BUTTONS);
    // Side buttons (#122): SDL3 X1/X2 are buttons 4/5 -> MOUSE_4/MOUSE_5 ("mouse4"/"mouse5" binds).
    static_assert(SDL_BUTTON_X1 == 4 && SDL_BUTTON_X2 == 5);
    static_assert(SDL_BUTTON_LEFT == 1 && SDL_BUTTON_MIDDLE == 2 && SDL_BUTTON_RIGHT == 3);

    bool mouseMoved = false;
    // SDL3 reports float motion; keep the sub-pixel rest for the next frame.
    static float motionRest[2]{};
    float motion[2]{motionRest[0], motionRest[1]};
    float scroll[2]{};
    const auto mousePrev = mouseState;
    mouseAxisState[2] = 0;
    mouseAxisState[3] = 0;

    SDL_Event events[MAX_MOUSE_EVENTS];
    SDL_PumpEvents();
    for (int batch = 0; batch < MAX_EVENT_BATCHES; ++batch)
    {
        const int count =
            SDL_PeepEvents(events, MAX_MOUSE_EVENTS, SDL_GETEVENT, SDL_EVENT_MOUSE_MOTION, SDL_EVENT_MOUSE_WHEEL);
        if (count <= 0)
            break;

        for (int i = 0; i < count; ++i)
        {
            const SDL_Event& event = events[i];

            switch (event.type)
            {
            case SDL_EVENT_MOUSE_MOTION:
                mouseMoved = true;
                motion[0] += event.motion.xrel;
                motion[1] += event.motion.yrel;
                mouseAxisState[0] = static_cast<int>(event.motion.x);
                mouseAxisState[1] = static_cast<int>(event.motion.y);
                break;

            case SDL_EVENT_MOUSE_BUTTON_DOWN:
            {
                if (event.button.button < 1 || event.button.button > COUNT_MOUSE_BUTTONS)
                    break;
                const auto idx = RemapIdx[event.button.button - 1];
                mouseState[idx] = true;
                cbStack.back()->IR_OnMousePress(IdxToKey[idx]);
                break;
            }
            case SDL_EVENT_MOUSE_BUTTON_UP:
            {
                if (event.button.button < 1 || event.button.button > COUNT_MOUSE_BUTTONS)
                    break;
                const auto idx = RemapIdx[event.button.button - 1];
                mouseState[idx] = false;
                cbStack.back()->IR_OnMouseRelease(IdxToKey[idx]);
                break;
            }
            case SDL_EVENT_MOUSE_WHEEL:
                // SDL3: x/y are the precise (float) values (SDL2 preciseX/preciseY).
                scroll[0] += event.wheel.x;
                scroll[1] += event.wheel.y;
                break;
            }
        }

        if (count < static_cast<int>(MAX_MOUSE_EVENTS))
            break;
    }
    SDL_FlushEvents(SDL_EVENT_MOUSE_ADDED, SDL_EVENT_MOUSE_REMOVED);

    // Trackpads deliver 0.1..0.5 per event: accumulate and emit whole steps, so slow scrolling
    // neither truncates to nothing nor fires a weapon switch per sub-step (#122).
    const auto steps = scrollAccumulator.Push(scroll[0], scroll[1]);
    mouseAxisState[2] = steps.x;
    mouseAxisState[3] = steps.y;
    if (steps.x || steps.y)
        mouseMoved = true;

    for (int i = 0; i < MOUSE_COUNT; ++i)
    {
        if (mouseState[i] && mousePrev[i])
            cbStack.back()->IR_OnMouseHold(IdxToKey[i]);
    }

    const int offs[2]{static_cast<int>(motion[0]), static_cast<int>(motion[1])};
    motionRest[0] = motion[0] - static_cast<float>(offs[0]);
    motionRest[1] = motion[1] - static_cast<float>(offs[1]);

    if (mouseMoved)
    {
        if (offs[0] || offs[1])
            cbStack.back()->IR_OnMouseMove(offs[0], offs[1]);

        if (steps.x || steps.y)
            cbStack.back()->IR_OnMouseWheel(static_cast<float>(steps.x), static_cast<float>(steps.y));
    }
}

void CInput::KeyUpdate()
{
    ZoneScoped;

    SDL_Event events[MAX_KEYBOARD_EVENTS];
    for (int batch = 0; batch < MAX_EVENT_BATCHES; ++batch)
    {
        const int count =
            SDL_PeepEvents(events, MAX_KEYBOARD_EVENTS, SDL_GETEVENT, SDL_EVENT_KEY_DOWN, SDL_EVENT_KEYMAP_CHANGED);
        if (count <= 0)
            break;

        // Let iGetAsyncKeyState work correctly during this frame immediately
        for (int i = 0; i < count; ++i)
        {
            const SDL_Event& event = events[i];

            switch (event.type)
            {
            case SDL_EVENT_KEY_DOWN:
                if (event.key.repeat)
                    continue;
                keyboardState[event.key.scancode] = true;
                break;

            case SDL_EVENT_KEY_UP:
                keyboardState[event.key.scancode] = false;
                break;
            }
        }

        if (keyboardState[SDL_SCANCODE_F4] && (keyboardState[SDL_SCANCODE_LALT] || keyboardState[SDL_SCANCODE_RALT]))
        {
            AltF4Pressed = true;
            xray::engine::GetEngine().Event.Defer("KERNEL:disconnect");
            xray::engine::GetEngine().Event.Defer("KERNEL:quit");
            SDL_FlushEvents(SDL_EVENT_KEYBOARD_ADDED, SDL_EVENT_SCREEN_KEYBOARD_HIDDEN);
            return;
        }

        if (currentInputType != KeyboardMouse)
            SetCurrentInputType(KeyboardMouse);

        for (int i = 0; i < count; ++i)
        {
            const SDL_Event& event = events[i];

            switch (event.type)
            {
            case SDL_EVENT_KEY_DOWN:
                if (event.key.repeat)
                    continue;
                cbStack.back()->IR_OnKeyboardPress(event.key.scancode);
                break;

            case SDL_EVENT_KEY_UP:
                cbStack.back()->IR_OnKeyboardRelease(event.key.scancode);
                break;

            case SDL_EVENT_TEXT_INPUT:
            {
                // Text typed before the input target changed (e.g. the `ё`/`§`/grave that opened or
                // closed the console, this frame or still queued from the last one) is not for it.
                if (xray::platform::IsStaleTextEvent(event.text.timestamp, textInputChangedNs))
                    continue;
                // Backspace / Enter / Escape are keys (IR_OnKeyboardPress), never text (#196).
                const std::string text = xray::platform::SanitizeTextInput(event.text.text ? event.text.text : "");
                if (!text.empty())
                    cbStack.back()->IR_OnTextInput(text.c_str()); // UTF-8; line_edit_control narrows to CP1251
                break;
            }

            case SDL_EVENT_KEYMAP_CHANGED:
                seqKeyMapChanged.Process();
                break;
            }
        }

        if (count < static_cast<int>(MAX_KEYBOARD_EVENTS))
            break;
    }
    SDL_FlushEvents(SDL_EVENT_KEYBOARD_ADDED, SDL_EVENT_SCREEN_KEYBOARD_HIDDEN);

    for (u32 i = 0; i < COUNT_KB_BUTTONS; ++i)
        if (keyboardState[i])
            cbStack.back()->IR_OnKeyboardHold(i);
}

bool ControllerState::attitude_changed() const
{
    // XXX: maybe check if magnitude is 0 instead?
    return gyroscope.similar(Fvector{0.f, 0.f, 0.f}, psControllerSensorDeadZone);
}

void CInput::ControllerUpdate()
{
    ZoneScoped;

    static constexpr int ControllerButtonToKey[] = {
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
        XR_CONTROLLER_BUTTON_MISC1,
        XR_CONTROLLER_BUTTON_PADDLE1,
        XR_CONTROLLER_BUTTON_PADDLE2,
        XR_CONTROLLER_BUTTON_PADDLE3,
        XR_CONTROLLER_BUTTON_PADDLE4,
        XR_CONTROLLER_BUTTON_TOUCHPAD,
    };
    static_assert(std::size(ControllerButtonToKey) == XR_CONTROLLER_BUTTON_COUNT);
    static_assert(SDL_GAMEPAD_AXIS_COUNT == 6, "Align the depending code with the changes in SDL_GamepadAxis.");

    static float axes[SDL_GAMEPAD_AXIS_COUNT]{};
    static constexpr ControllerAxisState pressedAxis{1.0f};
    static constexpr ControllerAxisState releasedAxis{};

    const auto releaseAndResetControllerState = [this]()
    {
        for (int i = 0; i < XR_CONTROLLER_BUTTON_COUNT; ++i)
        {
            if (controllerState.buttons[i])
            {
                controllerState.buttons[i] = false;
                if (!cbStack.empty())
                    cbStack.back()->IR_OnControllerRelease(ControllerButtonToKey[i], releasedAxis);
            }
        }
        static constexpr int axisCodes[] = {
            XR_CONTROLLER_AXIS_LEFT,
            XR_CONTROLLER_AXIS_RIGHT,
            XR_CONTROLLER_AXIS_TRIGGER_LEFT,
            XR_CONTROLLER_AXIS_TRIGGER_RIGHT,
        };
        static_assert(std::size(axisCodes) == XR_CONTROLLER_AXIS_COUNT);
        for (int i = 0; i < XR_CONTROLLER_AXIS_COUNT; ++i)
        {
            if (!fis_zero(controllerState.axes[i].magnitude))
            {
                controllerState.axes[i] = {};
                if (!cbStack.empty())
                    cbStack.back()->IR_OnControllerRelease(axisCodes[i], releasedAxis);
            }
        }
        std::fill(std::begin(axes), std::end(axes), 0.f);
        controllerState = {};
    };

    SDL_PumpEvents();

    SDL_Event events[MAX_CONTROLLER_EVENTS];
    for (int batch = 0; batch < MAX_EVENT_BATCHES; ++batch)
    {
        const int deviceCount = SDL_PeepEvents(events, MAX_CONTROLLER_EVENTS, SDL_GETEVENT, SDL_EVENT_GAMEPAD_ADDED,
                                               SDL_EVENT_GAMEPAD_REMAPPED);
        if (deviceCount <= 0)
            break;

        for (int i = 0; i < deviceCount; ++i)
        {
            const SDL_Event& event = events[i];
            switch (event.type)
            {
            case SDL_EVENT_GAMEPAD_ADDED:
                // SDL3: `which` is a joystick instance id (SDL2 gave a device index here)
                if (!SDL_GetGamepadFromID(event.gdevice.which))
                    OpenController(event.gdevice.which);
                break;

            case SDL_EVENT_GAMEPAD_REMOVED:
            {
                const auto controller = SDL_GetGamepadFromID(event.gdevice.which);
                if (controller)
                {
                    const auto it = std::find(controllers.begin(), controllers.end(), controller);
                    if (it != controllers.end())
                    {
                        controllers.erase(it);
                        SDL_CloseGamepad(controller);
                    }
                }
                if (static_cast<s32>(event.gdevice.which) == controllerState.id)
                    releaseAndResetControllerState();
                break;
            }

            case SDL_EVENT_GAMEPAD_REMAPPED:
                // We are skipping it,
                // but it's in the SDL_PeepEvents call
                // to make sure it's removed from event queue
                break;
            } // switch (event.type)
        }

        if (deviceCount < static_cast<int>(MAX_CONTROLLER_EVENTS))
            break;
    }

    SDL_FlushEvents(SDL_EVENT_JOYSTICK_AXIS_MOTION, SDL_EVENT_JOYSTICK_UPDATE_COMPLETE);

    const auto flushControllerInputAndTail = []()
    {
        // Preserve SDL_EVENT_GAMEPAD_ADDED..SDL_EVENT_GAMEPAD_REMAPPED (0x653..0x655).
        SDL_FlushEvents(SDL_EVENT_GAMEPAD_AXIS_MOTION, SDL_EVENT_GAMEPAD_BUTTON_UP);
        SDL_FlushEvents(SDL_EVENT_GAMEPAD_TOUCHPAD_DOWN, SDL_EVENT_GAMEPAD_STEAM_HANDLE_UPDATED);
    };

    if (!IsControllerAvailable())
    {
        releaseAndResetControllerState();
        if (currentInputType == Controller)
            SetCurrentInputType(KeyboardMouse);
        flushControllerInputAndTail();
        return;
    }

    const int axisBtnPeek =
        SDL_PeepEvents(nullptr, 0, SDL_PEEKEVENT, SDL_EVENT_GAMEPAD_AXIS_MOTION, SDL_EVENT_GAMEPAD_BUTTON_UP);
    const int touchpadPeek =
        SDL_PeepEvents(nullptr, 0, SDL_PEEKEVENT, SDL_EVENT_GAMEPAD_TOUCHPAD_DOWN, SDL_EVENT_GAMEPAD_TOUCHPAD_UP);
    const int count = std::max(axisBtnPeek, 0) + std::max(touchpadPeek, 0);

    if (count > 0)
    {
        if (currentInputType != Controller)
            SetCurrentInputType(Controller);
    }
    else if (currentInputType != Controller)
    {
        flushControllerInputAndTail();
        return;
    }

    bool axisMoved[SDL_GAMEPAD_AXIS_COUNT]{};
    const auto controllerPrev = controllerState;

    for (int batch = 0; batch < MAX_EVENT_BATCHES; ++batch)
    {
        const int rawAxisBtn = SDL_PeepEvents(events, MAX_CONTROLLER_EVENTS, SDL_GETEVENT,
                                              SDL_EVENT_GAMEPAD_AXIS_MOTION, SDL_EVENT_GAMEPAD_BUTTON_UP);
        const int axisBtnCount = std::max(rawAxisBtn, 0);
        int touchSensorCount = 0;
        if (axisBtnCount < static_cast<int>(MAX_CONTROLLER_EVENTS))
        {
            const int rawTouchSensor =
                SDL_PeepEvents(events + axisBtnCount, static_cast<int>(MAX_CONTROLLER_EVENTS) - axisBtnCount,
                               SDL_GETEVENT, SDL_EVENT_GAMEPAD_TOUCHPAD_DOWN, SDL_EVENT_GAMEPAD_SENSOR_UPDATE);
            touchSensorCount = std::max(rawTouchSensor, 0);
        }
        const int batchCount = axisBtnCount + touchSensorCount;
        if (batchCount <= 0)
            break;

        for (int i = 0; i < batchCount; ++i)
        {
            const SDL_Event& event = events[i];

            switch (event.type)
            {
            case SDL_EVENT_GAMEPAD_AXIS_MOTION:
            {
                if (event.gaxis.axis >= SDL_GAMEPAD_AXIS_COUNT)
                    break;
                const auto id = static_cast<s32>(event.gaxis.which);
                if (controllerState.id != id) // don't write if don't really need to
                    controllerState.id = id;

                axisMoved[event.gaxis.axis] = true;
                axes[event.gaxis.axis] = event.gaxis.value;
                break;
            }

            // SDL3 adds MISC2..MISC6 after TOUCHPAD; X-Ray has no keys for them.
            case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
            {
                if (event.gbutton.button >= std::size(ControllerButtonToKey))
                    break;
                const auto id = static_cast<s32>(event.gbutton.which);
                if (controllerState.id != id) // don't write if don't really need to
                    controllerState.id = id;

                controllerState.buttons[event.gbutton.button] = true;
                cbStack.back()->IR_OnControllerPress(ControllerButtonToKey[event.gbutton.button], pressedAxis);
                break;
            }

            case SDL_EVENT_GAMEPAD_BUTTON_UP:
            {
                if (event.gbutton.button >= std::size(ControllerButtonToKey))
                    break;
                const auto id = static_cast<s32>(event.gbutton.which);
                if (controllerState.id != id) // don't write if don't really need to
                    controllerState.id = id;

                controllerState.buttons[event.gbutton.button] = false;
                cbStack.back()->IR_OnControllerRelease(ControllerButtonToKey[event.gbutton.button], releasedAxis);
                break;
            }

            case SDL_EVENT_GAMEPAD_SENSOR_UPDATE:
            {
                if (controllerState.id != static_cast<s32>(event.gsensor.which))
                    break; // only use data from the recently used controller
                if (event.gsensor.sensor != SDL_SENSOR_GYRO)
                    break;

                controllerState.gyroscope =
                    Fvector{-event.gsensor.data[1], -event.gsensor.data[0], -event.gsensor.data[2]};
                if (controllerState.attitude_changed())
                    cbStack.back()->IR_OnControllerAttitudeChange(controllerState.gyroscope);
                break;
            }
            } // switch (event.type)
        }

        if (batchCount < static_cast<int>(MAX_CONTROLLER_EVENTS))
            break;
    }

    SDL_FlushEvents(SDL_EVENT_GAMEPAD_UPDATE_COMPLETE, SDL_EVENT_GAMEPAD_STEAM_HANDLE_UPDATED);

    for (int i = 0; i < XR_CONTROLLER_BUTTON_COUNT; ++i)
    {
        if (controllerState.buttons[i] && controllerPrev.buttons[i])
            cbStack.back()->IR_OnControllerHold(ControllerButtonToKey[i], pressedAxis);
    }

    const float innerDeadZone = psControllerStickInnerDeadZone * SDL_JOYSTICK_AXIS_MAX;
    const float outerDeadZone = psControllerStickOuterDeadZone * SDL_JOYSTICK_AXIS_MAX;

    const auto applyStickDeadZone = [&](Fvector2 axis) -> ControllerAxisState
    {
        float magnitude = axis.magnitude();

        if (magnitude <= innerDeadZone || psControllerStickInnerDeadZone >= 1.0f)
            return {};

        axis.div(magnitude);

        if (magnitude > outerDeadZone)
            magnitude = outerDeadZone;

        const float normalizedMagnitude = (magnitude - innerDeadZone) / (outerDeadZone - innerDeadZone);
        axis.mul(normalizedMagnitude);
        return {axis, normalizedMagnitude};
    };

    const auto applyTriggerDeadZone = [](float value) -> ControllerAxisState { return value / SDL_JOYSTICK_AXIS_MAX; };

    if (axisMoved[0] || axisMoved[1])
        controllerState.axis.left = applyStickDeadZone({axes[0], axes[1]});
    if (axisMoved[2] || axisMoved[3])
        controllerState.axis.right = applyStickDeadZone({axes[2], axes[3]});
    if (axisMoved[4])
        controllerState.axis.trigger_left = applyTriggerDeadZone(axes[4]);
    if (axisMoved[5])
        controllerState.axis.trigger_right = applyTriggerDeadZone(axes[5]);

    const auto checkAxis = [this](int axis, const ControllerAxisState& state, const ControllerAxisState& prevState)
    {
        const bool isActive = !fis_zero(state.magnitude);
        const bool isPrevActive = !fis_zero(prevState.magnitude);

        if (isActive && isPrevActive)
            cbStack.back()->IR_OnControllerHold(axis, state);
        else if (isActive)
            cbStack.back()->IR_OnControllerPress(axis, state);
        else if (isPrevActive)
            cbStack.back()->IR_OnControllerRelease(axis, state);
    };

    checkAxis(XR_CONTROLLER_AXIS_LEFT, controllerState.axis.left, controllerPrev.axis.left);
    checkAxis(XR_CONTROLLER_AXIS_RIGHT, controllerState.axis.right, controllerPrev.axis.right);
    checkAxis(XR_CONTROLLER_AXIS_TRIGGER_LEFT, controllerState.axis.trigger_left, controllerPrev.axis.trigger_left);
    checkAxis(XR_CONTROLLER_AXIS_TRIGGER_RIGHT, controllerState.axis.trigger_right, controllerPrev.axis.trigger_right);
}

bool KbdKeyToButtonName(const int dik, xr_string& result)
{
    if (dik >= 0)
    {
        cpcstr name = SDL_GetKeyName(SDL_GetKeyFromScancode((SDL_Scancode)dik, SDL_KMOD_NONE, false));
        if (name && name[0])
        {
            // SDL key names are UTF-8; the UI font is CP1251. `std::locale("")` was the user's
            // UTF-8 locale on macOS / Linux, so Cyrillic names came out as mojibake.
            result = xray::platform::Utf8ToCp1251(name).c_str();
            return true;
        }
    }

    return false;
}

bool OtherDevicesKeyToButtonName(const int btn, xr_string& /*result*/)
{
    if (btn > CInput::COUNT_KB_BUTTONS)
    {
        // XXX: Not implemented
        return false;
    }

    return false;
}

bool CInput::GetKeyName(const int dik, pstr dest_str, int dest_sz)
{
    xr_string keyname;
    bool result;

    if (dik < COUNT_KB_BUTTONS)
        result = KbdKeyToButtonName(dik, keyname);
    else
        result = OtherDevicesKeyToButtonName(dik, keyname);

    if (keyname.empty())
        return false;

    xr_strcpy(dest_str, dest_sz, keyname.c_str());
    return result;
}

bool CInput::iGetAsyncKeyState(const int key)
{
    if (key < COUNT_KB_BUTTONS)
        return keyboardState[key];

    if (key > MOUSE_INVALID && key < MOUSE_MAX)
    {
        const int idx = key - (MOUSE_INVALID + 1);
        return mouseState[idx];
    }

    if (key > XR_CONTROLLER_BUTTON_INVALID && key < XR_CONTROLLER_BUTTON_MAX)
    {
        const int idx = key - (XR_CONTROLLER_BUTTON_INVALID + 1);
        return controllerState.buttons[idx];
    }

    if (key > XR_CONTROLLER_AXIS_INVALID && key < XR_CONTROLLER_AXIS_MAX)
    {
        return !fis_zero(controllerState.get_axis(key).magnitude);
    }

    // unknown key ???
    return false;
}

void CInput::iGetAsyncScrollPos(Ivector2& p) const
{
    p = {mouseAxisState[2], mouseAxisState[3]};
}

bool CInput::iGetAsyncMousePos(Ivector2& p, bool global /*= false*/) const
{
    if (global)
    {
#if SDL_HAS_CAPTURE_AND_GLOBAL_MOUSE
        float x = 0.0f, y = 0.0f;
        SDL_GetGlobalMouseState(&x, &y);
        p = {static_cast<int>(x), static_cast<int>(y)};
        return true;
#endif
        // if SDL_HAS_CAPTURE_AND_GLOBAL_MOUSE unavailable
        // fallback to SDL_GetMouseState
        // but report false
    }
    float x = 0.0f, y = 0.0f;
    if (const auto input = PlatformInput())
        input->GetMouseState(&x, &y);
    else
        SDL_GetMouseState(&x, &y);
    p = {static_cast<int>(x), static_cast<int>(y)};
    return !global;
}

bool CInput::iSetMousePos(const Ivector2& p, bool global /*= false*/) const
{
    if (global)
    {
#if SDL_HAS_CAPTURE_AND_GLOBAL_MOUSE
        SDL_WarpMouseGlobal(static_cast<float>(p.x), static_cast<float>(p.y));
        return true;
#endif
        // if SDL_HAS_CAPTURE_AND_GLOBAL_MOUSE unavailable
        // fallback to SDL_WarpMouseInWindow
        // but report false
    }

    if (const auto input = PlatformInput())
        input->WarpMouse(*input.window, static_cast<float>(p.x), static_cast<float>(p.y));
    return !global;
}

void CInput::GrabInput(const bool grab)
{
    grabPending = false;

    // Self descriptive
    ShowCursor(!grab);

    if (const auto input = PlatformInput())
    {
        using xray::platform::WindowMode;
        // Confine the cursor only where it is wanted: relative mode (it confines anyway) or
        // fullscreen. A confined windowed cursor cannot reach the macOS title bar (#34).
        // SDL3 grabs the keyboard separately; X-Ray never grabbed it by default.
        const bool fullscreen = input.window->GetMode() != WindowMode::Windowed;
        input.window->SetMouseGrab(grab && (exclusiveInput || fullscreen));

        // Grab the mouse
        if (exclusiveInput)
            input->SetRelativeMouseMode(*input.window, grab);
    }

    // We're done here.
    inputGrabbed = grab;
}

bool CInput::CanGrabNow() const
{
    const auto input = PlatformInput();
    if (!input)
        return false;
    const auto& window = *input.window;

    float gx = 0.0f, gy = 0.0f;
    const bool buttonsDown = SDL_GetGlobalMouseState(&gx, &gy) != 0;
    int wx = 0, wy = 0, ww = 0, wh = 0;
    window.GetPosition(wx, wy); // client-area origin, global logical coordinates
    window.GetSize(ww, wh);
    const bool inClient = gx >= static_cast<float>(wx) && gy >= static_cast<float>(wy) &&
                          gx < static_cast<float>(wx + ww) && gy < static_cast<float>(wy + wh);

    return xray::platform::CanGrabMouseNow(window.GetMode(), window.HasInputFocus(), window.IsMinimized(), buttonsDown,
                                           inClient);
}

void CInput::GrabInputWhenReady()
{
    if (CanGrabNow())
    {
        GrabInput(true);
        return;
    }
    // Leave the cursor free (title-bar drag, Cmd-Tab in progress) and retry every frame.
    if (inputGrabbed)
        GrabInput(false);
    grabPending = true;
}

bool CInput::InputIsGrabbed() const
{
    return inputGrabbed;
}

void CInput::ShowCursor(const bool show)
{
    if (const auto input = PlatformInput())
        input->ShowCursor(show);
    else if (SDL_WasInit(SDL_INIT_VIDEO))
    {
        if (show)
            SDL_ShowCursor();
        else
            SDL_HideCursor();
    }
}

void CInput::SetCursor(const SDL_SystemCursor cursor)
{
    SDL_Cursor* expected_cursor = mouseCursors[cursor] ? mouseCursors[cursor] : mouseCursors[ImGuiMouseCursor_Arrow];
    if (expected_cursor && lastCursor != expected_cursor && SDL_WasInit(SDL_INIT_VIDEO))
    {
        SDL_SetCursor(expected_cursor);
        lastCursor = expected_cursor;
    }
}

void CInput::EnableTextInput()
{
    ++textInputCounter;

    if (textInputCounter == 1)
    {
        if (const auto input = PlatformInput()) // SDL3: text input is per window
            input->StartTextInput(*input.window);
    }

    // No SDL_PumpEvents() / flush here (#124): pumping inside KeyUpdate pulled the next key
    // events into the queue mid-dispatch. Text queued before now is dropped in KeyUpdate by
    // its timestamp instead.
    textInputChangedNs = SDL_GetTicksNS();
}

void CInput::DisableTextInput()
{
    --textInputCounter;
    if (textInputCounter < 0)
        textInputCounter = 0;

    if (textInputCounter == 0)
    {
        if (const auto input = PlatformInput())
            input->StopTextInput(*input.window);
    }

    textInputChangedNs = SDL_GetTicksNS(); // see EnableTextInput()
}

bool CInput::IsTextInputEnabled() const
{
    return textInputCounter > 0;
}

void CInput::RegisterKeyMapChangeWatcher(pureKeyMapChanged* watcher, int priority /*= REG_PRIORITY_NORMAL*/)
{
    seqKeyMapChanged.Add(watcher, priority);
}

void CInput::RemoveKeyMapChangeWatcher(pureKeyMapChanged* watcher)
{
    seqKeyMapChanged.Remove(watcher);
}

void CInput::iCapture(IInputReceiver* p)
{
    VERIFY(p);

    // change focus
    if (!cbStack.empty())
        cbStack.back()->IR_OnDeactivate();
    cbStack.push_back(p);
    cbStack.back()->IR_OnActivate();

    // prepare for _new_ controller
    controllerState = {};
}

void CInput::iRelease(IInputReceiver* p)
{
    if (p == cbStack.back())
    {
        cbStack.back()->IR_OnDeactivate();
        cbStack.pop_back();
        cbStack.back()->IR_OnActivate();
    }
    else
    {
        // we are not topmost receiver, so remove the nearest one
        for (size_t cnt = cbStack.size(); cnt > 0; --cnt)
            if (cbStack[cnt - 1] == p)
            {
                xr_vector<IInputReceiver*>::iterator it = cbStack.begin();
                std::advance(it, cnt - 1);
                cbStack.erase(it);
                break;
            }
    }
}

void CInput::OnAppActivate(void)
{
    // EnableTextInput() may run before Device::Initialize created the window
    // (console, -start scripts); start the per-window text input it skipped.
    if (textInputCounter > 0)
    {
        if (const auto input = PlatformInput(); input && !input->IsTextInputActive(*input.window))
            input->StartTextInput(*input.window);
    }

    if (CurrentIR())
        CurrentIR()->IR_OnActivate();

    mouseState.reset();
    keyboardState.reset();
    controllerState = {};
    scrollAccumulator.Reset();
}

void CInput::OnAppDeactivate(void)
{
    if (CurrentIR())
        CurrentIR()->IR_OnDeactivate();

    mouseState.reset();
    keyboardState.reset();
    controllerState = {};
    scrollAccumulator.Reset();
}

void CInput::OnFrame(void)
{
    ZoneScoped;

    if (AltF4Pressed)
        return;

    const auto frameStart = std::chrono::steady_clock::now();
    stats.FrameStart();
    stats.FrameTime.Begin();

    if (!SDL_WasInit(SDL_INIT_VIDEO))
    {
        stats.FrameTime.End();
        stats.FrameEnd();
        const auto elapsedNs =
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - frameStart).count();
        xray::engine::RecordInputProcessDurationNs(static_cast<u64>(std::max<std::int64_t>(0, elapsedNs)));
        return;
    }

    if (grabPending && CanGrabNow())
        GrabInput(true);

    if (xray::engine::GetDevice().dwPrecacheFrame == 0 && !xray::engine::GetDevice().IsAnselActive)
    {
        ControllerUpdate();
        KeyUpdate();
        MouseUpdate();
    }

    stats.FrameTime.End();
    stats.FrameEnd();
    const auto elapsedNs =
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - frameStart).count();
    xray::engine::RecordInputProcessDurationNs(static_cast<u64>(std::max<std::int64_t>(0, elapsedNs)));
}

IInputReceiver* CInput::CurrentIR()
{
    if (cbStack.size())
        return cbStack.back();

    return nullptr;
}

void CInput::ExclusiveMode(const bool exclusive)
{
    GrabInput(false);

    exclusiveInput = exclusive;

    GrabInput(true);
}

bool CInput::IsExclusiveMode() const
{
    return exclusiveInput;
}

void CInput::Feedback(FeedbackType type, float s1, float s2, float duration)
{
    const u16 s1_rumble = iFloor(u16(-1) * clampr(s1, 0.0f, 1.0f));
    const u16 s2_rumble = iFloor(u16(-1) * clampr(s2, 0.0f, 1.0f));
    const u32 duration_ms = duration < 0.f ? 0 : iFloor(duration * 1000.f);

    switch (type)
    {
    case FeedbackController:
    {
        if (controllerState.id != -1)
        {
            const auto controller = SDL_GetGamepadFromID(static_cast<SDL_JoystickID>(controllerState.id));
            SDL_RumbleGamepad(controller, s1_rumble, s2_rumble, duration_ms);
        }
        break;
    }

    case FeedbackTriggers:
    {
        if (controllerState.id != -1)
        {
            const auto controller = SDL_GetGamepadFromID(static_cast<SDL_JoystickID>(controllerState.id));
            SDL_RumbleGamepadTriggers(controller, s1_rumble, s2_rumble, duration_ms);
        }
        break;
    }

    default:
        NODEFAULT;
    }
}
