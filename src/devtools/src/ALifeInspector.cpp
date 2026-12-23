// A-Life Inspector (M3.6 #38): simulator summary + filterable object table over
// `IALifeDebugDataSource` (implemented by L4).

#include "devtools/DevPanels.hpp"

#include <imgui.h>

#include <algorithm>
#include <cinttypes>
#include <cstdio>

namespace xray::devtools
{
namespace
{
char ascii_lower(char c)
{
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

bool contains_nocase(std::string_view haystack, std::string_view needle)
{
    if (needle.empty())
        return true;
    const auto it = std::search(haystack.begin(), haystack.end(), needle.begin(), needle.end(),
                                [](char a, char b) { return ascii_lower(a) == ascii_lower(b); });
    return it != haystack.end();
}
} // namespace

void ALifeInspector::Filter(const std::vector<ALifeObjectInfo>& objects, std::string_view needle, bool online_only,
                            std::vector<const ALifeObjectInfo*>& out)
{
    out.clear();
    for (const ALifeObjectInfo& object : objects)
    {
        if (online_only && !object.online)
            continue;
        if (contains_nocase(object.name, needle) || contains_nocase(object.section, needle))
            out.push_back(&object);
    }
}

std::size_t ALifeInspector::Refresh()
{
    m_objects.clear();
    m_visible.clear();
    if (!m_source.IsAvailable())
        return 0;
    m_source.EnumerateObjects(m_objects);
    Filter(m_objects, m_filter, m_online_only, m_visible);
    return m_visible.size();
}

void ALifeInspector::on_tool_frame()
{
    bool& opened = get_open_state();
    if (!opened)
        return;

    if (!ImGui::Begin("A-Life Inspector", &opened, get_default_window_flags()))
    {
        ImGui::End();
        return;
    }
    if (!m_source.IsAvailable())
    {
        ImGui::TextDisabled("No A-Life simulator (main menu or -nogame).");
        ImGui::End();
        return;
    }

    const ALifeSummary summary = m_source.GetSummary();
    ImGui::Text("Objects   %u total, %u online", summary.objects_total, summary.objects_online);
    ImGui::Text("Level     %s", summary.actor_level.empty() ? "<none>" : summary.actor_level.c_str());
    ImGui::Text("Switch    %.1f m", summary.switch_distance);
    ImGui::Text("Game time %" PRIu64 " ms", summary.game_time);
    ImGui::Separator();

    char filter[128];
    std::snprintf(filter, sizeof(filter), "%s", m_filter.c_str());
    bool changed = false;
    if (ImGui::InputTextWithHint("##filter", "name or section", filter, sizeof(filter)))
    {
        m_filter = filter;
        changed = true;
    }
    ImGui::SameLine();
    changed |= ImGui::Checkbox("Online only", &m_online_only);

    // Enumerating thousands of objects every frame is wasteful: twice a second or on filter edits.
    const double now = ImGui::GetTime();
    if (changed || m_last_refresh < 0.0 || now - m_last_refresh >= refresh_period)
    {
        Refresh();
        m_last_refresh = now;
    }
    ImGui::Text("%zu shown", m_visible.size());
    constexpr ImGuiTableFlags table_flags =
        ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable;
    if (ImGui::BeginTable("##alife", 6, table_flags))
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("id");
        ImGui::TableSetupColumn("name");
        ImGui::TableSetupColumn("section");
        ImGui::TableSetupColumn("level");
        ImGui::TableSetupColumn("online");
        ImGui::TableSetupColumn("position");
        ImGui::TableHeadersRow();

        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(m_visible.size()));
        while (clipper.Step())
        {
            for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row)
            {
                const ALifeObjectInfo& o = *m_visible[static_cast<std::size_t>(row)];
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::Text("%u", static_cast<unsigned>(o.id));
                ImGui::TableSetColumnIndex(1);
                ImGui::TextUnformatted(o.name.c_str());
                ImGui::TableSetColumnIndex(2);
                ImGui::TextUnformatted(o.section.c_str());
                ImGui::TableSetColumnIndex(3);
                ImGui::TextUnformatted(o.level.c_str());
                ImGui::TableSetColumnIndex(4);
                ImGui::TextUnformatted(o.online ? "yes" : "no");
                ImGui::TableSetColumnIndex(5);
                ImGui::Text("%.1f %.1f %.1f", o.position[0], o.position[1], o.position[2]);
            }
        }
        ImGui::EndTable();
    }
    ImGui::End();
}
} // namespace xray::devtools
