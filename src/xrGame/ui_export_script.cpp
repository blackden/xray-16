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

                  class_<CMainMenu, CDialogHolder>("CMainMenu")
                      .def("GetGSVer", &CMainMenu::GetGSVer)
                      .def("GetDemoInfo", &CMainMenu::GetDemoInfo),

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
