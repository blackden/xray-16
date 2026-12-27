#include "pch.hpp"
#include "EditBox/UICustomEdit.h"
#include "Lines/UILines.h"
#include "xrCore/Text/StringConversion.hpp"

#include <algorithm>

// XXX: replace u32 and int with size_t

CUICustomEdit::CUICustomEdit() : CUIStatic("CUICustomEdit")
{
    m_editor_control = xray::ui::InputSource().CreateLineEdit(EDIT_BUF_SIZE);
    R_ASSERT2(m_editor_control, "ui_core: no line edit control");
    Init(EDIT_BUF_SIZE);

    TextItemControl()->SetVTextAlignment(valCenter);
    TextItemControl()->SetTextComplexMode(false);
    TextItemControl()->SetColoringMode(false);
    TextItemControl()->SetCutWordsMode(true);
    TextItemControl()->SetUseNewLineMode(false);

    m_out_str[0] = '\0';
    m_dx_cur = 0.0f;
    m_read_mode = false;
    m_force_update = true;
    m_last_key_state_time = 0;
    m_next_focus_capturer = NULL;

    UI().Focus().RegisterFocusable(this);
}

CUICustomEdit::~CUICustomEdit()
{
    m_editor_control.reset();
    UI().Focus().UnregisterFocusable(this);
}

xray::ui::IUILineEdit& CUICustomEdit::ec()
{
    VERIFY(m_editor_control);
    return *m_editor_control;
}

xray::ui::IUILineEdit const& CUICustomEdit::ec() const
{
    VERIFY(m_editor_control);
    return *m_editor_control;
}

void CUICustomEdit::Register_callbacks()
{
    ec().assign_callback(xray::platform::scancode::escape, xray::ui::IUILineEdit::ks_free,
                         Callback(this, &CUICustomEdit::press_escape));
    ec().assign_callback(xray::platform::scancode::return_key, xray::ui::IUILineEdit::ks_free,
                         Callback(this, &CUICustomEdit::press_commit));
    ec().assign_callback(xray::platform::scancode::kp_enter, xray::ui::IUILineEdit::ks_free,
                         Callback(this, &CUICustomEdit::press_commit));
    ec().assign_callback(xray::platform::scancode::grave, xray::ui::IUILineEdit::ks_free,
                         Callback(this, &CUICustomEdit::nothing));
    ec().assign_callback(xray::platform::scancode::tab, xray::ui::IUILineEdit::ks_free,
                         Callback(this, &CUICustomEdit::press_tab));
}

void CUICustomEdit::Init(u32 max_char_count, bool number_only_mode, bool read_mode, bool fn_mode)
{
    if (read_mode)
    {
        m_editor_control->init(max_char_count, xray::ui::IUILineEdit::im_read_only);
        m_editor_control->set_selected_mode(true);
        m_read_mode = true;
    }
    else
    {
        if (number_only_mode)
        {
            m_editor_control->init(max_char_count, xray::ui::IUILineEdit::im_number_only);
        }
        else if (fn_mode)
        {
            m_editor_control->init(max_char_count, xray::ui::IUILineEdit::im_file_name_mode);
        }
        else
        {
            m_editor_control->init(max_char_count);
        }
        m_editor_control->set_selected_mode(false);
        m_read_mode = false;
    }

    Register_callbacks();
    ClearText();

    m_bInputFocus = false;
}

void CUICustomEdit::InitCustomEdit(Fvector2 pos, Fvector2 size)
{
    inherited::SetWndPos(pos);
    inherited::SetWndSize(size);
}

void CUICustomEdit::SetPasswordMode(bool mode)
{
    TextItemControl()->SetPasswordMode(mode);
}

void CUICustomEdit::SendMessage(CUIWindow* pWnd, s16 msg, void* pData)
{
    // кто-то другой захватил клавиатуру
    if (msg == WINDOW_KEYBOARD_CAPTURE_LOST && m_bInputFocus)
    {
        CaptureFocus(false);
        GetMessageTarget()->SendMessage(this, EDIT_TEXT_COMMIT, NULL);
    }
}

bool CUICustomEdit::OnMouseAction(float x, float y, EUIMessages mouse_action)
{
    //	if (m_bFocusByDbClick)
    {
        if (mouse_action == WINDOW_LBUTTON_DB_CLICK && !m_bInputFocus)
        {
            CaptureFocus(true);
        }
    }

    if (mouse_action == WINDOW_LBUTTON_DOWN && !m_bInputFocus)
    {
        CaptureFocus(true);
    }
    return false;
}

bool CUICustomEdit::OnKeyboardAction(int dik, EUIMessages keyboard_action)
{
    if (!m_bInputFocus)
        return false;

    switch (keyboard_action)
    {
    case WINDOW_KEY_PRESSED:
        ec().on_key_press(dik);
        return true;

    case WINDOW_KEY_HOLD:
        ec().on_key_hold(dik);
        return true;

    case WINDOW_KEY_RELEASED:
        ec().on_key_release(dik);
        return true;
    }

    return false;
}

bool CUICustomEdit::OnTextInput(pcstr text)
{
    if (!m_bInputFocus)
        return false;

    ec().on_text_input(text);
    return true;
}

void CUICustomEdit::Update()
{
    ec().on_frame();

    if (!ec().get_key_state(xray::ui::IUILineEdit::ks_force))
    {
        m_last_key_state_time = xray::ui::FrameState().time_global;
    }

    inherited::Update();
}

void CUICustomEdit::Draw()
{
    Fvector2 pos, out;
    GetAbsolutePos(pos);
    IUIFont* font = TextItemControl()->m_pFont;

    if (ec().need_update() || m_force_update)
    {
        float ui_width = GetWidth();

        LPCSTR cursor_str = ec().str_before_cursor();
        const size_t cursor_str_size = xr_strlen(cursor_str);

        LPCSTR istr = cursor_str;
        float str_length = font->SizeOf_(istr);
        UI().ClientToScreenScaledWidth(str_length);

        size_t ix = 0;
        while ((str_length > ui_width) && (ix < cursor_str_size))
        {
            size_t next_ix = Utf8NextBoundary(cursor_str, ix, cursor_str_size);
            if (next_ix <= ix)
                next_ix = ix + 1;
            ix = next_ix;
            istr = cursor_str + ix;
            str_length = font->SizeOf_(istr);
            UI().ClientToScreenScaledWidth(str_length);
        }

        LPCSTR edit_str = ec().str_edit();
        const size_t str_size = xr_strlen(edit_str);
        if (ix > str_size)
            ix = Utf8SnapBoundary(edit_str, str_size, str_size);
        LPCSTR astr = edit_str + ix;
        const size_t rem = str_size - ix;
        const size_t max_out = std::min<size_t>(rem, sizeof(m_out_str) - 1);

        size_t jx = 0;
        m_out_str[0] = '\0';
        while (jx < max_out)
        {
            const size_t step = Utf8LeadSize(static_cast<u8>(astr[jx]));
            if (step == 0 || jx + step > max_out)
                break;
            const size_t next_jx = jx + step;
            memcpy(m_out_str, astr, next_jx);
            m_out_str[next_jx] = '\0';
            str_length = font->SizeOf_(m_out_str);
            UI().ClientToScreenScaledWidth(str_length);
            if (str_length > ui_width && jx > 0)
            {
                m_out_str[jx] = '\0';
                break;
            }
            jx = next_jx;
            if (str_length >= ui_width)
                break;
        }

        TextItemControl()->SetText(m_out_str);

        if (TextItemControl()->IsPasswordMode())
        {
            string256 passText;
            const size_t sz = std::min<size_t>(font->smart_strlen(istr), sizeof(passText) - 1);
            for (size_t i = 0; i < sz; i++)
                passText[i] = '*';
            passText[sz] = 0;
            m_dx_cur = font->SizeOf_(passText); // cursor_str
        }
        else
            m_dx_cur = font->SizeOf_(istr); // cursor_str

        m_force_update = false;
    }

    inherited::Draw();

    if (m_bInputFocus) // draw cursor here
    {
        out.x = pos.x + 0.0f + TextItemControl()->m_TextOffset.x + TextItemControl()->GetIndentByAlign();
        out.y = pos.y + 2.0f + TextItemControl()->m_TextOffset.y + TextItemControl()->GetVIndentByAlign();
        UI().ClientToScreenScaled(out);

        out.x += m_dx_cur; // cursor_str

        font->Out(out.x, out.y, "_");
    }
    font->OnRender();
}

void CUICustomEdit::Show(bool status)
{
    m_force_update = true;
    inherited::Show(status);
}

void CUICustomEdit::ClearText()
{
    ec().set_edit("");
}
void CUICustomEdit::SetText(LPCSTR str)
{
    ec().set_edit(str);
}
LPCSTR CUICustomEdit::GetText() const
{
    return ec().str_edit();
}
void CUICustomEdit::Enable(bool status)
{
    inherited::Enable(status);
    if (!status)
    {
        GetMessageTarget()->SendMessage(this, WINDOW_KEYBOARD_CAPTURE_LOST);
    }
}

// =======================================================

void CUICustomEdit::nothing() {};

void CUICustomEdit::press_escape()
{
    if (xr_strlen(ec().str_edit()) != 0)
    {
        if (!m_read_mode)
        {
            ec().set_edit("");
        }
    }
    else
    {
        CaptureFocus(false);
        GetParent()->SetKeyboardCapture(this, false);
        GetMessageTarget()->SendMessage(this, EDIT_TEXT_CANCEL, NULL);
    }
}

void CUICustomEdit::press_commit()
{
    CaptureFocus(false);
    GetParent()->SetKeyboardCapture(this, false);
    GetMessageTarget()->SendMessage(this, EDIT_TEXT_COMMIT, NULL);
}

void CUICustomEdit::press_tab()
{
    if (!m_next_focus_capturer)
        return;

    CaptureFocus(false);
    GetParent()->SetKeyboardCapture(this, false);
    GetMessageTarget()->SendMessage(this, EDIT_TEXT_COMMIT, NULL);
    GetParent()->SetKeyboardCapture(m_next_focus_capturer, true);
    m_next_focus_capturer->CaptureFocus(true);
}

void CUICustomEdit::CaptureFocus(bool bCapture)
{
    if (bCapture)
    {
        GetParent()->SetKeyboardCapture(this, true);
        ec().on_ir_capture();
    }
    else
    {
        ec().on_ir_release();
    }

    m_bInputFocus = bCapture;
}
