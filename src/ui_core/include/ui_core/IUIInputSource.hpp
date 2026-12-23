#pragma once

// L2 `ui_core` (M3.5 #37): input contract of the UI. The engine implements it over CInput and
// the key binding tables (L3 `xrEngine/UIHost.cpp`); tests use a mock. Key codes (`dik`) are the
// engine codes of L1 `platform/InputCodes.hpp`; actions are `platform/InputActions.hpp`.

#include "xrCore/xr_types.h"
#include "xrCore/_vector2.h"
#include "xrCore/fastdelegate.h"

#include "platform/InputActions.hpp"
#include "platform/InputCodes.hpp"

#include <memory>

namespace xray::ui
{
// Single-line text editor state machine (L3: `text_editor::line_edit_control`).
class IUILineEdit
{
public:
    using Callback = fastdelegate::FastDelegate0<void>;

    // Values match `text_editor::init_mode`.
    enum InitMode : u32
    {
        im_standart = 0,
        im_number_only,
        im_read_only,
        im_file_name_mode,
    };

    // Values match `text_editor::key_state` (the ones the UI uses).
    enum KeyState : u32
    {
        ks_free = 0,
        ks_force = u32(-1),
    };

    virtual ~IUILineEdit() = default;

    virtual void init(size_t buffer_size, InitMode mode = im_standart) = 0;
    virtual void set_selected_mode(bool status) = 0;
    virtual void assign_callback(int dik, KeyState state, const Callback& callback) = 0;

    virtual void on_ir_capture() = 0;
    virtual void on_ir_release() = 0;
    virtual void on_key_press(int dik) = 0;
    virtual void on_key_hold(int dik) = 0;
    virtual void on_key_release(int dik) = 0;
    virtual void on_text_input(pcstr text) = 0;
    virtual void on_frame() = 0;

    [[nodiscard]] virtual bool get_key_state(KeyState mask) const = 0;
    [[nodiscard]] virtual bool need_update() const = 0;
    [[nodiscard]] virtual pcstr str_edit() const = 0;
    [[nodiscard]] virtual pcstr str_before_cursor() const = 0;
    virtual void set_edit(pcstr str) = 0;
};

class IUIInputSource
{
public:
    virtual ~IUIInputSource() = default;

    // Async state of a key / mouse button (`dik`).
    [[nodiscard]] virtual bool KeyState(int dik) const = 0;
    // Mouse position in window logical points.
    virtual bool GetMousePos(Ivector2& pos) const = 0;
    virtual bool SetMousePos(const Ivector2& pos) = 0;
    [[nodiscard]] virtual bool IsExclusiveMode() const = 0;
    [[nodiscard]] virtual bool IsControllerActive() const = 0;

    // Key binding tables.
    [[nodiscard]] virtual bool IsBinded(EGameActions action, int dik,
                                        EKeyContext context = EKeyContext::Undefined) const = 0;
    [[nodiscard]] virtual EGameActions GetBindedAction(int dik, EKeyContext context = EKeyContext::Undefined) const = 0;
    [[nodiscard]] virtual EGameActions ActionNameToId(pcstr name) const = 0; // silent; kNOTBINDED
    [[nodiscard]] virtual int KeynameToDik(pcstr name) const = 0;            // silent; scancode::unknown

    [[nodiscard]] virtual std::unique_ptr<IUILineEdit> CreateLineEdit(size_t buffer_size) = 0;
};
} // namespace xray::ui
