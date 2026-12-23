#include "pch.hpp"

#include "ui_debug.h"
#include "ui_base.h"
#include "ui_styles.h"

CUIDebuggable::~CUIDebuggable()
{
    UnregisterDebuggable();
}

void CUIDebuggable::RegisterDebuggable()
{
    UI().Debugger().Register(this);
}

void CUIDebuggable::UnregisterDebuggable()
{
    // Windows may outlive UICore (L4 shutdown order); its debugger list is gone with it.
    if (xray::ui::CurrentCore())
        UI().Debugger().Unregister(this);
}

void CUIDebugger::Register(CUIDebuggable* debuggable)
{
#ifndef MASTER_GOLD
    m_root_windows.emplace_back(debuggable);
#endif
}

void CUIDebugger::Unregister(CUIDebuggable* debuggable)
{
#ifndef MASTER_GOLD
    const auto it = std::find(m_root_windows.begin(), m_root_windows.end(), debuggable);
    if (it != m_root_windows.end())
        m_root_windows.erase(it);

    if (m_state.selected == debuggable)
        m_state.selected = nullptr;
    if (m_state.newSelected == debuggable)
        m_state.newSelected = nullptr;
    if (m_state.examined == debuggable)
        m_state.examined = nullptr;
#endif
}

void CUIDebugger::SetSelected(CUIDebuggable* debuggable)
{
    m_state.selected = debuggable;
    m_state.newSelected = debuggable;
}

CUIDebugger::CUIDebugger()
{
    ResetSettings();
}

CUIDebugger::~CUIDebugger()
{
    Detach();
}

void CUIDebugger::Attach()
{
    if (m_attached || !xray::ui::HasContext())
        return;
    xray::ui::Hooks().AttachDebugger(this);
    m_attached = true;
}

void CUIDebugger::Detach()
{
    if (!m_attached)
        return;
    m_attached = false;
    if (xray::ui::HasContext())
        xray::ui::Hooks().AttachDebugger(nullptr);
}

void CUIDebugger::OnUIReset()
{
    m_state.selected = nullptr;
    m_state.newSelected = nullptr;
    m_state.examined = nullptr;
}

void CUIDebugger::CommitSelection()
{
    if (m_state.selected != m_state.newSelected)
        m_state.selected = m_state.newSelected;
}

void CUIDebugger::ResetSettings()
{
    CUIDebuggerSettings settings{
        {
            /*.normal                      =*/color_rgba(0, 0, 255, 200),
            /*.normalHovered               =*/color_rgba(0, 0, 255, 255),
            /*.examined                    =*/color_rgba(0, 255, 255, 255),
            /*.focused                     =*/color_rgba(255, 215, 0, 255),
            /*.focusableValuable           =*/color_rgba(0, 255, 0, 200),
            /*.focusableValuableHovered    =*/color_rgba(0, 255, 0, 255),
            /*.focusableNonValuable        =*/color_rgba(255, 0, 0, 200),
            /*.focusableNonValuableHovered =*/color_rgba(255, 0, 0, 255),
            /*.directionArrow              =*/color_rgba(255, 255, 255, 255),
            /*.directionText               =*/color_rgba(0, 0, 0, 255),
        },
        /*.drawWndRects =*/true,
        /*.coloredRects =*/false,
    };
    m_state.settings = settings;
}

void CUIDebugger::ApplySetting(pcstr line)
{
    auto& settings = m_state.settings;

    int i{};
    u32 color{};

    if (sscanf(line, "ColoredRects=%d", &i) == 1)
        settings.coloredRects = i != 0;
    else if (sscanf(line, "NormalColor=0x%X", &color) == 1)
        settings.colors.normal = color;
    else if (sscanf(line, "NormalHoveredColor=0x%X", &color) == 1)
        settings.colors.normalHovered = color;
    else if (sscanf(line, "ExaminedColor=0x%X", &color) == 1)
        settings.colors.examined = color;
    else if (sscanf(line, "FocusedColor=0x%X", &color) == 1)
        settings.colors.focused = color;
    else if (sscanf(line, "FocusableValuableColor=0x%X", &color) == 1)
        settings.colors.focusableValuable = color;
    else if (sscanf(line, "FocusableValuableHoveredColor=0x%X", &color) == 1)
        settings.colors.focusableValuableHovered = color;
    else if (sscanf(line, "FocusableNonValuableColor=0x%X", &color) == 1)
        settings.colors.focusableNonValuable = color;
    else if (sscanf(line, "FocusableNonValuableHoveredColor=0x%X", &color) == 1)
        settings.colors.focusableNonValuableHovered = color;
    else if (sscanf(line, "DirectionArrowColor=0x%X", &color) == 1)
        settings.colors.directionArrow = color;
    else if (sscanf(line, "DirectionTextColor=0x%X", &color) == 1)
        settings.colors.directionText = color;
}

void CUIDebugger::SaveSettings(xr_string& out) const
{
    const auto& settings = m_state.settings;
    const auto& colors = settings.colors;

    string128 line;
    const auto append = [&](pcstr key, u32 value, bool hex)
    {
        xr_sprintf(line, hex ? "%s=0x%X\n" : "%s=%u\n", key, value);
        out += line;
    };
    append("ColoredRects", settings.coloredRects ? 1 : 0, false);
    append("NormalColor", colors.normal, true);
    append("NormalHoveredColor", colors.normalHovered, true);
    append("ExaminedColor", colors.examined, true);
    append("FocusedColor", colors.focused, true);
    append("FocusableValuableColor", colors.focusableValuable, true);
    append("FocusableValuableHoveredColor", colors.focusableValuableHovered, true);
    append("FocusableNonValuableColor", colors.focusableNonValuable, true);
    append("FocusableNonValuableHoveredColor", colors.focusableNonValuableHovered, true);
    append("DirectionArrowColor", colors.directionArrow, true);
    append("DirectionTextColor", colors.directionText, true);
}

size_t CUIDebugger::EstimateSettingsSize() const
{
    // Additional space for '\n' will be also reserved
    // because std::size also counts '\0'

    constexpr size_t NUMBER_SIZE = 1;    // number serving as bool
    constexpr size_t HEXNUMBER_SIZE = 8; // 8 for the 32-bit value in hexadecimal format

    // Count bytes for each line
    size_t size = 0;

    // "ColoredRects=%d\n"
    size += std::size("ColoredRects=") + NUMBER_SIZE;

    // "NormalColor=0x%X\n"
    size += std::size("NormalColor=0x") + HEXNUMBER_SIZE;

    // "NormalHoveredColor=0x%X\n"
    size += std::size("NormalHoveredColor=0x") + HEXNUMBER_SIZE;

    // "ExaminedColor=0x%X\n"
    size += std::size("ExaminedColor=0x") + HEXNUMBER_SIZE;

    // "FocusedColor=0x%X\n"
    size += std::size("FocusedColor=0x") + HEXNUMBER_SIZE;

    // "FocusableValuableColor=0x%X\n"
    size += std::size("FocusableValuableColor=0x") + HEXNUMBER_SIZE;

    // "FocusableValuableHoveredColor=0x%X\n"
    size += std::size("FocusableValuableHoveredColor=0x") + HEXNUMBER_SIZE;

    // "FocusableNonValuableColor=0x%X\n"
    size += std::size("FocusableNonValuableColor=0x") + HEXNUMBER_SIZE;

    // "FocusableNonValuableHoveredColor=0x%X\n"
    size += std::size("FocusableNonValuableHoveredColor=0x") + HEXNUMBER_SIZE;

    // "DirectionArrowColor=0x%X\n"
    size += std::size("DirectionArrowColor=0x") + HEXNUMBER_SIZE;

    // "DirectionTextColor=0x%X\n"
    size += std::size("DirectionTextColor=0x") + HEXNUMBER_SIZE;

    return size;
}
