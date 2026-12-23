#pragma once

// L4 Lua export nodes of the L2 `ui_core` widgets (M3.5 #37): ui_core does not depend on
// `scripting`, so each widget class has a proxy here (bodies in ui_core_script_export.cpp). L4
// classes name these proxies as script export dependencies instead of the widget classes.

#include "xrScriptEngine/ScriptExporter.hpp"

namespace xray::ui_script
{
struct UIStyleManagerScriptExport
{
    DECLARE_SCRIPT_REGISTER_FUNCTION();
};

struct CUIFocusSystemScriptExport
{
    DECLARE_SCRIPT_REGISTER_FUNCTION();
};

struct CUITextureMasterScriptExport
{
    DECLARE_SCRIPT_REGISTER_FUNCTION();
};

struct CUIWindowScriptExport
{
    DECLARE_SCRIPT_REGISTER_FUNCTION();
};

struct CUIFrameWindowScriptExport
{
    DECLARE_SCRIPT_REGISTER_FUNCTION(CUIWindowScriptExport);
};

struct CUIFrameLineWndScriptExport
{
    DECLARE_SCRIPT_REGISTER_FUNCTION(CUIWindowScriptExport);
};

struct CUIScrollViewScriptExport
{
    DECLARE_SCRIPT_REGISTER_FUNCTION(CUIWindowScriptExport);
};

struct CUIListBoxScriptExport
{
    DECLARE_SCRIPT_REGISTER_FUNCTION(CUIScrollViewScriptExport);
};

struct CUIListBoxItemScriptExport
{
    DECLARE_SCRIPT_REGISTER_FUNCTION(CUIFrameLineWndScriptExport);
};

struct CUIListWndScriptExport
{
    DECLARE_SCRIPT_REGISTER_FUNCTION(CUIWindowScriptExport);
};

struct CUIStaticScriptExport
{
    DECLARE_SCRIPT_REGISTER_FUNCTION(CUIWindowScriptExport);
};

struct CUIButtonScriptExport
{
    DECLARE_SCRIPT_REGISTER_FUNCTION(CUIStaticScriptExport, CUIWindowScriptExport);
};

struct CUIListItemScriptExport
{
    DECLARE_SCRIPT_REGISTER_FUNCTION(CUIButtonScriptExport);
};

struct CUITabControlScriptExport
{
    DECLARE_SCRIPT_REGISTER_FUNCTION(CUIWindowScriptExport);
};

struct CUIComboBoxScriptExport
{
    DECLARE_SCRIPT_REGISTER_FUNCTION(CUIWindowScriptExport);
};

struct CUIProgressBarScriptExport
{
    DECLARE_SCRIPT_REGISTER_FUNCTION(CUIWindowScriptExport);
};

struct CUIPropertiesBoxScriptExport
{
    DECLARE_SCRIPT_REGISTER_FUNCTION(CUIFrameWindowScriptExport);
};

struct CUIEditBoxScriptExport
{
    DECLARE_SCRIPT_REGISTER_FUNCTION(CUIWindowScriptExport);
};

struct CUIMessageBoxScriptExport
{
    DECLARE_SCRIPT_REGISTER_FUNCTION(CUIStaticScriptExport);
};

struct CUIOptionsManagerScriptExport
{
    DECLARE_SCRIPT_REGISTER_FUNCTION();
};
} // namespace xray::ui_script
