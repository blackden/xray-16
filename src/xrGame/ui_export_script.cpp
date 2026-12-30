#include "pch_script.h"

#include "MainMenu.h"

#include "xrUICore/ComboBox/UIComboBox.h"

// Including CScriptXmlInit to prevent it being optimized out by the linker
#include "ScriptXMLInit.h" // don't remove!

#include "ui/UIScriptWnd.h"
#include "ui/UIMapInfo.h"
#include "ui/UIMessageBoxEx.h"
#include "ui/UIMMShniaga.h"
#include "ui/UISleepStatic.h"

namespace
{
struct NullLoginMngr
{
    luabind::object get_current_profile() const { return luabind::object{}; }
    void logout() const {}
    pcstr get_nick_from_registry() const { return ""; }
    bool get_remember_me_from_registry() const { return false; }
};

struct NullAccountMngr
{
};

struct NullProfileStore
{
};

struct NullPatchProgress
{
    bool GetInProgress() const { return false; }
    float GetProgress() const { return 0.f; }
    pcstr GetFlieName() const { return ""; }
};

NullLoginMngr* GetNullLoginMngr(CMainMenu*)
{
    static NullLoginMngr instance;
    return &instance;
}

NullAccountMngr* GetNullAccountMngr(CMainMenu*)
{
    static NullAccountMngr instance;
    return &instance;
}

NullProfileStore* GetNullProfileStore(CMainMenu*)
{
    static NullProfileStore instance;
    return &instance;
}

NullPatchProgress* GetNullPatchProgress(CMainMenu*)
{
    static NullPatchProgress instance;
    return &instance;
}

void CancelNullDownload(CMainMenu*) {}
} // namespace

void CDialogHolder::script_register(lua_State* luaState)
{
    using namespace luabind;

    module(luaState)[class_<CDialogHolder>("CDialogHolder")
                         .def("TopInputReceiver", &CDialogHolder::TopInputReceiver)
                         .def("MainInputReceiver", &CDialogHolder::TopInputReceiver)
                         .def("SetTopInputReceiver", &CDialogHolder::SetMainInputReceiver)
                         .def("SetMainInputReceiver", &CDialogHolder::SetMainInputReceiver)
                         .def("start_stop_menu", &CDialogHolder::StartStopMenu)
                         .def("AddDialogToRender", &CDialogHolder::AddDialogToRender)
                         .def("RemoveDialogToRender", &CDialogHolder::RemoveDialogToRender)];
}

void CUIDialogWnd::script_register(lua_State* luaState)
{
    using namespace luabind;

    module(luaState)[class_<CUIDialogWnd, CUIWindow>("CUIDialogWnd")
                         .def("ShowDialog", &CUIDialogWnd::ShowDialog)
                         .def("HideDialog", &CUIDialogWnd::HideDialog)
                         .def("GetHolder", &CUIDialogWnd::GetHolder)
                         .def("SetHolder", &CUIDialogWnd::SetHolder),

                     class_<CUIMessageBoxEx, CUIDialogWnd>("CUIMessageBoxEx")
                         .def(constructor<>())
                         .def("Init", &CUIMessageBoxEx::InitMessageBox)
                         .def("InitMessageBox", &CUIMessageBoxEx::InitMessageBox)
                         .def("SetText", &CUIMessageBoxEx::SetText)
                         .def("GetHost", &CUIMessageBoxEx::GetHost)
                         .def("GetPassword", &CUIMessageBoxEx::GetPassword)];
}

void CMainMenu::script_register(lua_State* luaState)
{
    using namespace luabind;

    // Lua name stays "CGameFont": scripts use CGameFont.alLeft/alCenter/alRight.
    module(
        luaState)[class_<IUIFont>("CGameFont")
                      .enum_(
                          "EAligment")[value("alLeft", int(IUIFont::alLeft)), value("alRight", int(IUIFont::alRight)),
                                       value("alCenter", int(IUIFont::alCenter))],

                  class_<NullLoginMngr>("NullLoginMngr")
                      .def("get_current_profile", &NullLoginMngr::get_current_profile)
                      .def("logout", &NullLoginMngr::logout)
                      .def("get_nick_from_registry", &NullLoginMngr::get_nick_from_registry)
                      .def("get_remember_me_from_registry", &NullLoginMngr::get_remember_me_from_registry),

                  class_<NullAccountMngr>("NullAccountMngr"),

                  class_<NullProfileStore>("NullProfileStore"),

                  class_<NullPatchProgress>("NullPatchProgress")
                      .def("GetInProgress", &NullPatchProgress::GetInProgress)
                      .def("GetProgress", &NullPatchProgress::GetProgress)
                      .def("GetFlieName", &NullPatchProgress::GetFlieName),

                  class_<CMainMenu, CDialogHolder>("CMainMenu")
                      .def("IsActive", &CMainMenu::IsActive)
                      .def("GetGSVer", &CMainMenu::GetGSVer)
                      .def("GetDemoInfo", &CMainMenu::GetDemoInfo)
                      .def("GetLoginMngr", &GetNullLoginMngr)
                      .def("GetAccountMngr", &GetNullAccountMngr)
                      .def("GetProfileStore", &GetNullProfileStore)
                      .def("GetPatchProgress", &GetNullPatchProgress)
                      .def("CancelDownload", &CancelNullDownload),

                  class_<CUIMMShniaga, CUIWindow>("CUIMMShniaga")
                      .enum_("enum_page_id")[value("epi_main", CUIMMShniaga::epi_main),
                                             value("epi_new_game", CUIMMShniaga::epi_new_game),
                                             value("epi_new_network_game", CUIMMShniaga::epi_new_network_game)]
                      .def("SetVisibleMagnifier", &CUIMMShniaga::SetVisibleMagnifier)
                      .def("SetPage", &CUIMMShniaga::SetPage)
                      .def("ShowPage", &CUIMMShniaga::ShowPage)];

    module(luaState, "main_menu")[def("get_main_menu", &MainMenu)];
}

void CUISleepStatic::script_register(lua_State* luaState)
{
    using namespace luabind;

    module(luaState)[class_<CUISleepStatic, CUIStatic>("CUISleepStatic").def(constructor<>())];
}
