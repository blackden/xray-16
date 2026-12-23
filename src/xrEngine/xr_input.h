#pragma once

#include <bitset>

#include <SDL3/SDL.h>

#include "xrCore/_vector2.h"

#include "platform/InputCodes.hpp"
#include "platform/TextInput.hpp"

// Desktop targets only (Linux/macOS); mirrors the ImGui SDL3 backend gate.
#if !defined(__ANDROID__) && !(defined(__APPLE__) && TARGET_OS_IOS) && !defined(__amigaos4__)
#define SDL_HAS_CAPTURE_AND_GLOBAL_MOUSE 1
#else
#define SDL_HAS_CAPTURE_AND_GLOBAL_MOUSE 0
#endif

DECLARE_MESSAGE(KeyMapChanged);

// Key code enums (EMouseButton, EControllerButton, EControllerAxis) live in L1 `platform` so L2
// services (ui_core) can name them without this header; the SDL values are checked here.
static_assert(MOUSE_INVALID == SDL_SCANCODE_COUNT,
              "platform/InputCodes.hpp: MOUSE_INVALID must equal SDL_SCANCODE_COUNT");
static_assert(xray::platform::scancode::unknown == SDL_SCANCODE_UNKNOWN);
static_assert(xray::platform::scancode::escape == SDL_SCANCODE_ESCAPE);
static_assert(xray::platform::scancode::return_key == SDL_SCANCODE_RETURN);
static_assert(xray::platform::scancode::kp_enter == SDL_SCANCODE_KP_ENTER);
static_assert(xray::platform::scancode::grave == SDL_SCANCODE_GRAVE);
static_assert(xray::platform::scancode::tab == SDL_SCANCODE_TAB);
static_assert(SDL_GAMEPAD_AXIS_COUNT == 6, "EControllerAxis needs to be updated to match changes in SDL_GamepadAxis.");
static_assert(XR_CONTROLLER_BUTTON_TOUCHPAD - XR_CONTROLLER_BUTTON_A == SDL_GAMEPAD_BUTTON_TOUCHPAD,
              "EControllerButton must follow SDL_GamepadButton up to TOUCHPAD.");

// ControllerAxisState: platform/InputCodes.hpp.

struct ControllerState
{
    union
    {
        ControllerAxisState axes[XR_CONTROLLER_AXIS_COUNT]{};
        struct
        {
            ControllerAxisState left;
            ControllerAxisState right;
            ControllerAxisState trigger_left;
            ControllerAxisState trigger_right;
        } axis;
    };
    static_assert(sizeof(axes) == sizeof(axis), "New axis added in EControllerAxis. "
                                                "Please, add new corresponding *named* axis.");

    std::bitset<XR_CONTROLLER_BUTTON_COUNT> buttons;

    Fvector gyroscope{};

    s32 id{-1}; // The current active controller ID

    const ControllerAxisState& get_axis(const int key) const noexcept
    {
        if (key > XR_CONTROLLER_AXIS_INVALID && key < XR_CONTROLLER_AXIS_MAX)
        {
            const int idx = key - (XR_CONTROLLER_AXIS_INVALID + 1);
            return axes[idx];
        }
        static ControllerAxisState dummy{};
        return dummy;
    }

    bool attitude_changed() const;
};

class IInputReceiver;

class CInput : public pureFrame, public pureAppActivate, public pureAppDeactivate
{
public:
    enum FeedbackType
    {
        FeedbackController, // Entire gamepad
        FeedbackTriggers,
    };

    enum InputType : u8
    {
        KeyboardMouse,
        Controller,
    };

    enum
    {
        COUNT_MOUSE_BUTTONS = MOUSE_COUNT,
        COUNT_MOUSE_AXIS = 4,
        COUNT_KB_BUTTONS = SDL_SCANCODE_COUNT,
    };

    struct InputStatistics
    {
        CStatTimer FrameTime;

        void FrameStart() { FrameTime.FrameStart(); }
        void FrameEnd() { FrameTime.FrameEnd(); }
    };

private:
    InputStatistics stats;

    std::bitset<COUNT_KB_BUTTONS> keyboardState;
    std::bitset<COUNT_MOUSE_BUTTONS> mouseState;
    int mouseAxisState[COUNT_MOUSE_AXIS]{};
    ControllerState controllerState;

    // Trackpads send fractional wheel deltas: whole steps go to receivers, the rest carries (#122).
    xray::platform::ScrollAccumulator scrollAccumulator;

    xr_vector<IInputReceiver*> cbStack;

    xr_vector<SDL_Gamepad*> controllers;

    void SetCurrentInputType(InputType type);

    void MouseUpdate();
    void KeyUpdate();
    void ControllerUpdate();

    void OpenController(SDL_JoystickID id);

    MessageRegistry<pureKeyMapChanged> seqKeyMapChanged;

    int textInputCounter{};
    // SDL_GetTicksNS() of the last text-input start/stop: older text events are dropped.
    u64 textInputChangedNs{};

    InputType currentInputType{KeyboardMouse};

    bool exclusiveInput{};
    bool inputGrabbed{};
    // GrabInputWhenReady() waits for focus / the end of a title-bar drag; polled in OnFrame().
    bool grabPending{};

    bool CanGrabNow() const;

    SDL_Cursor* mouseCursors[SDL_SYSTEM_CURSOR_COUNT]{};
    SDL_Cursor* lastCursor{};

public:
    const InputStatistics& GetStats() const { return stats; }
    void DumpStatistics(class IGameFont& font, class IPerformanceAlert* alert);

    void iCapture(IInputReceiver* pc);
    void iRelease(IInputReceiver* pc);

    bool iGetAsyncKeyState(const int key);
    const auto& iGetAsyncControllerState() const { return controllerState; }
    bool iAnyMouseButtonDown() const { return mouseState.any(); }
    bool iAnyKeyButtonDown() const { return keyboardState.any(); }
    bool iAnyControllerButtonDown() const { return controllerState.buttons.any(); }

    void iGetAsyncScrollPos(Ivector2& p) const;
    bool iGetAsyncMousePos(Ivector2& p, bool global = false) const;
    bool iSetMousePos(const Ivector2& p, bool global = false) const;

    void GrabInput(const bool grab);
    // GrabInput(true) once the main window has focus and is not minimized; in a window, also
    // once no mouse button is held and the cursor is in the client area (title-bar drag, #34).
    void GrabInputWhenReady();
    bool InputIsGrabbed() const;

    void ShowCursor(const bool show);
    void SetCursor(const SDL_SystemCursor cursor);

    void EnableTextInput();
    void DisableTextInput();
    bool IsTextInputEnabled() const;

    void RegisterKeyMapChangeWatcher(pureKeyMapChanged* watcher, int priority = REG_PRIORITY_NORMAL);
    void RemoveKeyMapChangeWatcher(pureKeyMapChanged* watcher);

    CInput(const bool exclusive = true);
    ~CInput();

    virtual void OnFrame();
    virtual void OnAppActivate();
    virtual void OnAppDeactivate();

    IInputReceiver* CurrentIR();

    bool IsControllerAvailable() const { return !controllers.empty(); }

    auto GetCurrentInputType() const { return currentInputType; }
    auto IsCurrentInputTypeController() const { return GetCurrentInputType() == InputType::Controller; }
    auto IsCurrentInputTypeKeyboardMouse() const { return GetCurrentInputType() == InputType::KeyboardMouse; }

public:
    void ExclusiveMode(const bool exclusive);
    bool IsExclusiveMode() const;
    bool GetKeyName(const int dik, pstr dest, int dest_sz);

    /**
     *  Start a gamepad vibration effect
     *  Each call to this function cancels any previous vibration effect, and calling it with 0 intensity stops any
     * vibration.
     *
     *  @param type Feedback source
     *  @param s1 The intensity of the low frequency (left) motor or left trigger motor, from 0 to 1
     *  @param s2 The intensity of the high frequency (right) motor or right trigger motor, from 0 to 1
     *  @param duration The duration of the rumble effect, in seconds
     */
    void Feedback(FeedbackType type, float s1, float s2, float duration);
};

extern CInput* pInput;
