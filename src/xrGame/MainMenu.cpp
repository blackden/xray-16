#include "StdAfx.h"
#include "MainMenu.h"
#include "GamePersistent.h"
#include "Level.h"
#include "ui/UIDialogWnd.h"
#include "ui/UIMessageBoxEx.h"
#include "xrEngine/XR_IOConsole.h"
#include "xrEngine/IGame_Level.h"
#include "xrEngine/CameraManager.h"
#include "xrEngine/xr_level_controller.h"
#include "xrUICore/XML/UITextureMaster.h"
#include "ui/UIXmlInit.h"
#include <SDL3/SDL.h>
#include "xrUICore/Buttons/UIBtnHint.h"
#include "xrUICore/Cursor/UICursor.h"
#include "game_type.h"

#include "DemoInfo.h"
#include "DemoInfo_Loader.h"

#include "Common/object_broker.h"

#include "xrEngine/xr_input.h"
#include "xrEngine/DevToolsHost.h"

#include "devtools/BuildInfo.hpp"

#include <imgui.h>
#include <string>

// fwd. decl.
extern bool bShowPauseString;

// #define DEMO_BUILD

constexpr cpcstr ErrMsgBoxTemplate[] = {"message_box_invalid_pass",
                                        "message_box_invalid_host",
                                        "message_box_session_full",
                                        "message_box_server_reject",
                                        "message_box_cdkey_in_use",
                                        "message_box_cdkey_disabled",
                                        "message_box_cdkey_invalid",
                                        "message_box_different_version",
                                        "message_box_gs_service_not_available",
                                        "message_box_sb_master_server_connect_failed",
                                        "msg_box_no_new_patch",
                                        "msg_box_connect_to_master_server",
                                        "msg_box_kicked_by_server",
                                        "msg_box_error_loading",
                                        "message_box_download_level"};

extern bool b_shniaganeed_pp;

CMainMenu* MainMenu()
{
    return (CMainMenu*)g_pGamePersistent->m_pMainMenu;
};

CMainMenu::CMainMenu()
{
    ZoneScoped;

    m_Flags.zero();
    m_startDialog = nullptr;

    class CResetEventCb : public CEventNotifierCallbackWithCid
    {
        CMainMenu* m_mainmenu;

    public:
        CResetEventCb(CID cid, CMainMenu* mm) : CEventNotifierCallbackWithCid(cid), m_mainmenu(mm) {}
        void ProcessEvent() override { m_mainmenu->OnScriptEngineReset(); }
    };

    class CStartedEventCb : public CEventNotifierCallbackWithCid
    {
        CMainMenu* m_mainmenu;

    public:
        CStartedEventCb(CID cid, CMainMenu* mm) : CEventNotifierCallbackWithCid(cid), m_mainmenu(mm) {}
        void ProcessEvent() override { m_mainmenu->OnScriptEngineStarted(); }
    };

    m_script_reset_event_cid = ai().template Subscribe<CResetEventCb>(CAI_Space::EVENT_SCRIPT_ENGINE_RESET, this);
    m_script_started_event_cid = ai().template Subscribe<CStartedEventCb>(CAI_Space::EVENT_SCRIPT_ENGINE_STARTED, this);

    m_screenshotFrame = u32(-1);
    if (xray::engine::GetDevice().b_is_Ready)
        OnDeviceCreate();
    g_btnHint = NULL;
    g_statHint = NULL;
    m_deactivated_frame = 0;

    m_NeedErrDialog = ErrNoError;
    m_start_time = 0;

    m_demo_info_loader = NULL;

    g_btnHint = xr_new<CUIButtonHint>();
    g_statHint = xr_new<CUIButtonHint>();

    for (cpcstr name : ErrMsgBoxTemplate)
    {
        CUIMessageBoxEx* msgBox = m_pMB_ErrDlgs.emplace_back(xr_new<CUIMessageBoxEx>());
        if (!msgBox->InitMessageBox(name))
        {
            m_pMB_ErrDlgs.pop_back();
            xr_delete(msgBox);
        }
    }

    xray::engine::GetDevice().seqFrame.Add(this, REG_PRIORITY_LOW - 1000);
}

CMainMenu::~CMainMenu()
{
    xray::engine::GetDevice().seqFrame.Remove(this);

    xr_delete(g_btnHint);
    xr_delete(g_statHint);

    xr_delete(m_startDialog);

    xr_delete(m_demo_info_loader);
    delete_data(m_pMB_ErrDlgs);

    ai().Unsubscribe(m_script_reset_event_cid, CAI_Space::EVENT_SCRIPT_ENGINE_RESET);
    ai().Unsubscribe(m_script_started_event_cid, CAI_Space::EVENT_SCRIPT_ENGINE_STARTED);
}

void CMainMenu::Activate(bool bActivate)
{
    if (m_Flags.test(flActive) == bActivate)
        return;
    if (m_Flags.test(flGameSaveScreenshot))
        return;
    if ((m_screenshotFrame == xray::engine::GetDevice().dwFrame) ||
        (m_screenshotFrame == xray::engine::GetDevice().dwFrame - 1) ||
        (m_screenshotFrame == xray::engine::GetDevice().dwFrame + 1))
        return;

    bool b_is_single = IsGameTypeSingle();

    if (bActivate)
    {
        b_shniaganeed_pp = true;
        xray::engine::GetDevice().Pause(TRUE, FALSE, TRUE, "mm_activate1");
        m_Flags.set(flActive | flNeedChangeCapture, TRUE);

        m_Flags.set(flRestoreCursor, GetUICursor().IsVisible());

        if (!ReloadUI())
            return;

        m_Flags.set(flRestoreConsole, xray::engine::GetConsole()->bVisible);

        if (b_is_single)
            m_Flags.set(flRestorePause, xray::engine::GetDevice().Paused());

        xray::engine::GetConsole()->Hide();

        if (b_is_single)
        {
            m_Flags.set(flRestorePauseStr, bShowPauseString);
            bShowPauseString = FALSE;
            if (!m_Flags.test(flRestorePause))
                xray::engine::GetDevice().Pause(TRUE, TRUE, FALSE, "mm_activate2");
        }

        if (xray::engine::GetGameLevel())
        {
            if (b_is_single)
            {
                xray::engine::GetDevice().seqFrame.Remove(xray::engine::GetGameLevel());
            }
            xray::engine::GetDevice().seqRender.Remove(xray::engine::GetGameLevel());
            CCameraManager::ResetPP();
        };
        xray::engine::GetDevice().seqRender.Add(this, 4); // 1-console 2-cursor 3-tutorial

        xray::engine::GetConsole()->Execute("stat_memory");
    }
    else
    {
        m_deactivated_frame = xray::engine::GetDevice().dwFrame;
        m_Flags.set(flActive, FALSE);
        m_Flags.set(flNeedChangeCapture, TRUE);

        xray::engine::GetDevice().seqRender.Remove(this);

        const bool show = xray::engine::GetConsole()->bVisible;
        if (show)
            xray::engine::GetConsole()->Hide();

        IR_Release();
        if (show)
            xray::engine::GetConsole()->Show();

        if (m_startDialog && m_startDialog->IsShown())
            m_startDialog->HideDialog();

        CleanInternals();
        if (xray::engine::GetGameLevel())
        {
            if (b_is_single)
            {
                xray::engine::GetDevice().seqFrame.Add(xray::engine::GetGameLevel());
            }
            xray::engine::GetDevice().seqRender.Add(xray::engine::GetGameLevel());
        };
        if (m_Flags.test(flRestoreConsole))
            xray::engine::GetConsole()->Show();

        if (b_is_single)
        {
            if (!m_Flags.test(flRestorePause))
                xray::engine::GetDevice().Pause(FALSE, TRUE, FALSE, "mm_deactivate1");

            bShowPauseString = m_Flags.test(flRestorePauseStr);
        }

        if (m_Flags.test(flRestoreCursor))
            GetUICursor().Show();

        xray::engine::GetDevice().Pause(FALSE, TRUE, TRUE, "mm_deactivate2");

        /* Xottab_DUTY:

           Original code does Device.Reset() twice
           if we are in main menu and game level exist

           The first time is normal reset
           The second one happens when
           we are closing main menu

           Probable reason is that level needs to be precached

           I changed Mixed and Debug to do precache only
           instead of resetting entire Device

           XXX: find any problems that may happen
        */
        if (m_Flags.test(flNeedVidRestart))
        {
            m_Flags.set(flNeedVidRestart, FALSE);
#ifdef NDEBUG
            xray::engine::GetDevice().Reset();
#else
            // Do only a precache for Debug and Mixed
            xray::engine::GetDevice().PreCache(2, false);
#endif
        }
    }
}

bool CMainMenu::ReloadUI()
{
    m_Flags.set(flNeedUIRestart, false);
    if (m_startDialog)
    {
        if (m_startDialog->IsShown())
            m_startDialog->HideDialog();
        CleanInternals();
    }
    IFactoryObject* dlg = xray::engine::GetEngine().External.pCreate(xray::make_clsid("MAIN_MNU"));
    if (!dlg)
    {
        m_Flags.set(flActive | flNeedChangeCapture, FALSE);
        return false;
    }
    xr_delete(m_startDialog);

    m_startDialog = smart_cast<CUIDialogWnd*>(dlg);
    VERIFY(m_startDialog);
    m_startDialog->m_bWorkInPause = true;
    m_startDialog->ShowDialog(true);
    return true;
}

bool CMainMenu::IsActive() const
{
    return m_Flags.test(flActive);
}
bool CMainMenu::CanSkipSceneRendering()
{
    return IsActive() && !m_Flags.test(flGameSaveScreenshot);
}

void CMainMenu::IR_OnActivate()
{
    MarkForemost(true);
}

void CMainMenu::IR_OnDeactivate()
{
    MarkForemost(false);
}

// IInputReceiver
void CMainMenu::IR_OnMousePress(int btn)
{
    if (!IsActive())
        return;

    IR_OnKeyboardPress(btn);
};

void CMainMenu::IR_OnMouseRelease(int btn)
{
    if (!IsActive())
        return;

    IR_OnKeyboardRelease(btn);
};

void CMainMenu::IR_OnMouseHold(int btn)
{
    if (!IsActive())
        return;

    IR_OnKeyboardHold(btn);
};

void CMainMenu::IR_OnMouseMove(int x, int y)
{
    if (!IsActive())
        return;
    CDialogHolder::IR_UIOnMouseMove(x, y);
};

bool IWantMyMouseBackScreamed = false;
void CMainMenu::IR_OnKeyboardPress(int dik)
{
    if (!IsActive())
        return;

    if ((xray::engine::GetInput()->iGetAsyncKeyState(SDL_SCANCODE_LALT) ||
         xray::engine::GetInput()->iGetAsyncKeyState(SDL_SCANCODE_RALT)) &&
        (xray::engine::GetInput()->iGetAsyncKeyState(SDL_SCANCODE_LGUI) ||
         xray::engine::GetInput()->iGetAsyncKeyState(SDL_SCANCODE_RGUI)))
    {
        IWantMyMouseBackScreamed = true;
        xray::engine::GetInput()->GrabInput(false);
        xray::engine::GetDevice().SetWindowDraggable(true);
    }

    switch (GetBindedAction(dik))
    {
    case kSCREENSHOT:
        xray::engine::Runtime().render->Screenshot();
        return;

    case kCONSOLE:
        xray::engine::GetConsole()->Show();
        return;

    case kEDITOR:
        xray::engine::GetDevice().editor().SwitchToNextState();
        return;
    }

    CDialogHolder::IR_UIOnKeyboardPress(dik);
};

void CMainMenu::IR_OnKeyboardRelease(int dik)
{
    if (!IsActive())
        return;

    if (IWantMyMouseBackScreamed)
    {
        IWantMyMouseBackScreamed = false;
        xray::engine::GetInput()->GrabInput(true);
        xray::engine::GetDevice().SetWindowDraggable(false);
    }

    CDialogHolder::IR_UIOnKeyboardRelease(dik);
};

void CMainMenu::IR_OnKeyboardHold(int dik)
{
    if (!IsActive())
        return;

    CDialogHolder::IR_UIOnKeyboardHold(dik);
};

void CMainMenu::IR_OnTextInput(pcstr text)
{
    if (!IsActive())
        return;

    CDialogHolder::IR_UIOnTextInput(text);
}

void CMainMenu::IR_OnMouseWheel(float x, float y)
{
    if (!IsActive())
        return;

    CDialogHolder::IR_UIOnMouseWheel(x, y);
}

void CMainMenu::IR_OnControllerPress(int dik, const ControllerAxisState& state)
{
    if (!IsActive())
        return;

    if (dik > XR_CONTROLLER_BUTTON_INVALID && dik < XR_CONTROLLER_BUTTON_MAX)
    {
        IR_OnKeyboardPress(dik);
        return;
    }
    CDialogHolder::IR_UIOnControllerPress(dik, state);
}

void CMainMenu::IR_OnControllerRelease(int dik, const ControllerAxisState& state)
{
    if (!IsActive())
        return;

    if (dik > XR_CONTROLLER_BUTTON_INVALID && dik < XR_CONTROLLER_BUTTON_MAX)
    {
        IR_OnKeyboardRelease(dik);
        return;
    }
    CDialogHolder::IR_UIOnControllerRelease(dik, state);
}

void CMainMenu::IR_OnControllerHold(int dik, const ControllerAxisState& state)
{
    if (!IsActive())
        return;

    if (dik > XR_CONTROLLER_BUTTON_INVALID && dik < XR_CONTROLLER_BUTTON_MAX)
    {
        IR_OnKeyboardHold(dik);
        return;
    }
    CDialogHolder::IR_UIOnControllerHold(dik, state);
}

bool CMainMenu::OnRenderPPUI_query()
{
    return IsActive() && !m_Flags.test(flGameSaveScreenshot) && b_shniaganeed_pp;
}

void CMainMenu::OnRender()
{
    ZoneScoped;

    if (m_Flags.test(flGameSaveScreenshot))
        return;

    xray::engine::Runtime().render->RenderMenu();
    if (!OnRenderPPUI_query())
    {
        DoRenderDialogs();
        UI().RenderFont();
    }
}

void CMainMenu::OnRenderPPUI_main()
{
    if (!IsActive())
        return;

    if (m_Flags.test(flGameSaveScreenshot))
        return;

    UI().pp_start();

    if (OnRenderPPUI_query())
    {
        DoRenderDialogs();
        UI().RenderFont();
    }

    UI().pp_stop();
}

void CMainMenu::OnRenderPPUI_PP()
{
    if (!IsActive())
        return;

    if (m_Flags.test(flGameSaveScreenshot))
        return;

    UI().pp_start();

    for (auto& window : m_pp_draw_wnds)
        window->Draw();

    UI().pp_stop();
}
/*
void CMainMenu::StartStopMenu(CUIDialogWnd* pDialog, bool bDoHideIndicators)
{
    pDialog->m_bWorkInPause = true;
    CDialogHolder::StartStopMenu(pDialog, bDoHideIndicators);
}*/

// pureFrame
void CMainMenu::OnFrame()
{
    ZoneScoped;

    if (m_Flags.test(flNeedChangeCapture))
    {
        m_Flags.set(flNeedChangeCapture, FALSE);
        if (m_Flags.test(flActive))
            IR_Capture();
        else
            IR_Release();
    }
    CDialogHolder::OnFrame();

    // screenshot stuff
    if (m_Flags.test(flGameSaveScreenshot) && xray::engine::GetDevice().dwFrame > m_screenshotFrame)
    {
        FlushPendingSaveScreenshot();
    }

    if (IsActive())
    {
        CheckForErrorDlg();
        if (m_Flags.test(flNeedUIRestart))
        {
            m_Flags.set(flNeedUIRestart, false);
            if (ReloadUI() && m_startDialog)
                m_startDialog->SendMessage(m_startDialog, MAIN_MENU_RELOADED, NULL);
        }
        if (xray::engine::GetGameLevel())
        {
            CLevel* lvl = smart_cast<CLevel*>(xray::engine::GetGameLevel());
            if (lvl && lvl->IsGoldenRequested())
            {
                bShowPauseString = false;
                if (GetUICursor().IsVisible())
                {
                    GetUICursor().SetUICursorPosition({0.0f, 0.0f});
                    GetUICursor().Hide();
                }
                for (auto* mb : m_pMB_ErrDlgs)
                {
                    if (mb && mb->IsShown())
                        mb->HideDialog();
                }
                lvl->GoldenAutotestTickFromMainMenu();
            }
        }
    }
}

void CMainMenu::FlushPendingSaveScreenshot()
{
    if (!m_Flags.test(flGameSaveScreenshot))
        return;

    m_Flags.set(flGameSaveScreenshot, FALSE);
    if (xray::engine::Runtime().render)
        xray::engine::Runtime().render->Screenshot(IRender::SM_FOR_GAMESAVE, m_screenshot_name);

    if (xray::engine::GetGameLevel() && m_Flags.test(flActive))
    {
        xray::engine::GetDevice().seqFrame.Remove(xray::engine::GetGameLevel());
        xray::engine::GetDevice().seqRender.Remove(xray::engine::GetGameLevel());
    }

    if (m_Flags.test(flRestoreConsole))
        xray::engine::GetConsole()->Show();
}

void CMainMenu::OnDeviceCreate() {}
void CMainMenu::Screenshot(IRender::ScreenshotMode mode, LPCSTR name)
{
    if (mode != IRender::SM_FOR_GAMESAVE)
    {
        xray::engine::Runtime().render->Screenshot(mode, name);
    }
    else
    {
        m_Flags.set(flGameSaveScreenshot, TRUE);
        xr_strcpy(m_screenshot_name, name);
        if (xray::engine::GetGameLevel() && m_Flags.test(flActive))
        {
            xray::engine::GetDevice().seqFrame.Add(xray::engine::GetGameLevel());
            xray::engine::GetDevice().seqRender.Add(xray::engine::GetGameLevel());
        };
        m_screenshotFrame = xray::engine::GetDevice().dwFrame + 1;
        m_Flags.set(flRestoreConsole, xray::engine::GetConsole()->bVisible);
        xray::engine::GetConsole()->Hide();
    }
}

void CMainMenu::RegisterPPDraw(CUIWindow* w)
{
    UnregisterPPDraw(w);
    m_pp_draw_wnds.push_back(w);
}

void CMainMenu::UnregisterPPDraw(CUIWindow* w)
{
    m_pp_draw_wnds.erase(std::remove(m_pp_draw_wnds.begin(), m_pp_draw_wnds.end(), w), m_pp_draw_wnds.end());
}

void CMainMenu::SetErrorDialog(EErrorDlg ErrDlg)
{
    m_NeedErrDialog = ErrDlg;
};
void CMainMenu::CheckForErrorDlg()
{
    if (m_NeedErrDialog == ErrNoError)
        return;
    m_pMB_ErrDlgs[m_NeedErrDialog]->ShowDialog(false);
    m_NeedErrDialog = ErrNoError;
};

bool CMainMenu::FillDebugTree(const CUIDebugState& debugState)
{
#ifndef MASTER_GOLD
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnDoubleClick | ImGuiTreeNodeFlags_OpenOnArrow;
    if (debugState.selected == this)
        flags |= ImGuiTreeNodeFlags_Selected;

    const bool open = ImGui::TreeNodeEx(this, flags, "Main menu (%s)", GetDebugType());
    if (ImGui::IsItemClicked())
        debugState.select(this);

    if (open)
    {
        CDialogHolder::FillDebugTree(debugState);
        if (m_startDialog)
            m_startDialog->FillDebugTree(debugState);
        else
            ImGui::BulletText("Please, open main menu to see it's structure");
        ImGui::TreePop();
    }

    return open;
#else
    UNUSED(debugState);
    return false;
#endif
}

void CMainMenu::DestroyInternal(bool bForce)
{
    if (m_startDialog && ((m_deactivated_frame < xray::engine::GetDevice().dwFrame + 4) || bForce))
    {
        m_startDialog->HideDialog();
        xr_delete(m_startDialog);
    }
}

void CMainMenu::OnScriptEngineReset()
{
    if (g_pGamePersistent)
        GamePersistent().CancelPendingSaveCallbacks();
    // Tear down any existing main-menu Lua dialog before SetupScriptEngine() closes the old lua_State*.
    DestroyInternal(true);
    if (IsActive())
        CleanInternals();
}

void CMainMenu::OnScriptEngineStarted()
{
    if (IsActive())
        ReloadUI();
}

void CMainMenu::OnSessionTerminate(LPCSTR reason)
{
    if (m_NeedErrDialog == SessionTerminate && (xray::engine::GetDevice().dwTimeGlobal - m_start_time) < 8000)
        return;

    m_start_time = xray::engine::GetDevice().dwTimeGlobal;
    LPCSTR str = StringTable().translate("ui_st_kicked_by_server").c_str();
    pstr text;

    if (reason && xr_strlen(reason) && reason[0] == '@')
    {
        STRCONCAT(text, reason + 1);
    }
    else
    {
        STRCONCAT(text, str, " ", reason);
    }

    m_pMB_ErrDlgs[SessionTerminate]->SetText(StringTable().translate(text).c_str());
    SetErrorDialog(CMainMenu::SessionTerminate);
}

void CMainMenu::OnLoadError(LPCSTR module)
{
    LPCSTR str = StringTable().translate("ui_st_error_loading").c_str();
    string1024 Text;
    strconcat(sizeof(Text), Text, str, " ");
    xr_strcat(Text, sizeof(Text), module);
    m_pMB_ErrDlgs[LoadingError]->SetText(Text);
    SetErrorDialog(CMainMenu::LoadingError);
}

void CMainMenu::SetNeedVidRestart()
{
    m_Flags.set(flNeedVidRestart, TRUE);
}
void CMainMenu::OnDeviceReset()
{
    if (IsActive() && xray::engine::GetGameLevel())
        SetNeedVidRestart();
}

void CMainMenu::OnUIReset()
{
    // At this point, we may still be executing Lua script.
    // It is not safe to recreate the menu here; defer to OnFrame() only while active
    // (inactive menus already rebuild from scratch via ReloadUI() inside Activate(true)).
    if (IsActive())
        m_Flags.set(flNeedUIRestart, true);
}

// Main menu version label (formerly GAME_VERSION from xrGameSpy_MainDefs.h): fork version + git
// sha7 + build id (#183). Lua keeps the returned pointer only for the SetText call, but the string
// is built once into a function-local static, so the pointer stays valid for the process lifetime.
LPCSTR CMainMenu::GetGSVer()
{
    static const std::string version = xray::devtools::GetBuildVersionString();
    return version.c_str();
}

demo_info const* CMainMenu::GetDemoInfo(LPCSTR file_name)
{
    if (!m_demo_info_loader)
    {
        m_demo_info_loader = xr_new<demo_info_loader>();
    }
    return m_demo_info_loader->get_demofile_info(file_name);
}
