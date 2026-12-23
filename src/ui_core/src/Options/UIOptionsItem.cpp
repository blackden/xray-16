#include "pch.hpp"
#include "Options/UIOptionsItem.h"
#include "Options/UIOptionsManager.h"

CUIOptionsManager CUIOptionsItem::m_optionsManager;

CUIOptionsItem::CUIOptionsItem() : m_dep(sdNothing) {}
CUIOptionsItem::~CUIOptionsItem()
{
    m_optionsManager.UnRegisterItem(this);
}

void CUIOptionsItem::AssignProps(const shared_str& entry, const shared_str& group)
{
    m_optionsManager.RegisterItem(this, group);
    m_entry = entry;
}

void CUIOptionsItem::SendMessage2Group(pcstr group, pcstr message)
{
    m_optionsManager.SendMessage2Group(group, message);
}

void CUIOptionsItem::OnMessage(LPCSTR message)
{
    // do nothing
}

pcstr CUIOptionsItem::GetOptStringValue() const
{
    return xray::ui::ConsoleSink().GetString(m_entry.c_str());
}

void CUIOptionsItem::SaveOptStringValue(LPCSTR val) const
{
    xr_string command = m_entry.c_str();
    command += " ";
    command += val;
    xray::ui::ConsoleSink().Execute(command.c_str());
}

void CUIOptionsItem::GetOptIntegerValue(int& val, int& min, int& max) const
{
    val = xray::ui::ConsoleSink().GetInteger(m_entry.c_str(), min, max);
}

void CUIOptionsItem::SaveOptIntegerValue(int val) const
{
    string512 command;
    xr_sprintf(command, "%s %d", m_entry.c_str(), val);
    xray::ui::ConsoleSink().Execute(command);
}

void CUIOptionsItem::GetOptFloatValue(float& val, float& min, float& max) const
{
    val = xray::ui::ConsoleSink().GetFloat(m_entry.c_str(), min, max);
}

void CUIOptionsItem::SaveOptFloatValue(float val) const
{
    string512 command;
    xr_sprintf(command, "%s %f", m_entry.c_str(), val);
    xray::ui::ConsoleSink().Execute(command);
}

bool CUIOptionsItem::GetOptBoolValue() const
{
    return xray::ui::ConsoleSink().GetBool(m_entry.c_str());
}

void CUIOptionsItem::SaveOptBoolValue(bool val) const
{
    string512 command;
    xr_sprintf(command, "%s %s", m_entry.c_str(), (val) ? "1" : "0");
    xray::ui::ConsoleSink().Execute(command);
}

pcstr CUIOptionsItem::GetOptTokenValue() const
{
    return xray::ui::ConsoleSink().GetToken(m_entry.c_str());
}

const xr_token* CUIOptionsItem::GetOptToken() const
{
    return xray::ui::ConsoleSink().GetXRToken(m_entry.c_str());
}

void CUIOptionsItem::RequestDependentRestart() const
{
    if (m_dep == sdVidRestart)
        m_optionsManager.DoVidRestart();
    else if (m_dep == sdSndRestart)
        m_optionsManager.DoSndRestart();
    else if (m_dep == sdUIRestart)
        m_optionsManager.DoUIRestart();
    else if (m_dep == sdSystemRestart)
        m_optionsManager.DoSystemRestart();
}

void CUIOptionsItem::SaveOptValue()
{
    if (!IsChangedOptValue())
        return;

    m_applied = true;
    RequestDependentRestart();
}

void CUIOptionsItem::OnChangedOptValue()
{
    if (m_dep == sdApplyOnChange)
        SaveOptValue();
}

// Derived classes first put the backup into the widget, then call this.
void CUIOptionsItem::UndoOptValue()
{
    if (m_dep == sdApplyOnChange)
    {
        SaveOptValue();
        return;
    }

    // An accepted value (e.g. a new `vid_mode`) is already in the console: write the backup
    // back and flag the restart again, or the rollback only changes the widget (#213). The
    // base SaveOptValue() cannot flag it here: the widget equals the backup by now.
    if (!m_applied)
        return;
    m_applied = false;
    SaveOptValue();
    RequestDependentRestart();
}
