// Weather Gate panel (M3.6 #38): rain / leaves gating at the camera over `IWeatherDebugSource`.

#include "devtools/DevPanels.hpp"
#include "devtools/ImGuiHelpers.hpp"

#include <imgui.h>

namespace xray::devtools
{
float WeatherGatePanel::RejectRatio(const WeatherGateSnapshot& snapshot)
{
    if (snapshot.born_attempts == 0)
        return 0.0f;
    return static_cast<float>(snapshot.born_rejected) / static_cast<float>(snapshot.born_attempts);
}

bool WeatherGatePanel::Sample()
{
    WeatherGateSnapshot snapshot;
    m_has_data = m_source.GetWeatherGateSnapshot(snapshot);
    if (!m_has_data)
        return false;
    m_last = std::move(snapshot);
    m_history[m_history_head] = m_last.sky_probe;
    m_history_head = (m_history_head + 1) % history_size;
    if (m_history_count < history_size)
        ++m_history_count;
    return true;
}

std::vector<float> WeatherGatePanel::sky_probe_history() const
{
    std::vector<float> out;
    out.reserve(m_history_count);
    const std::size_t start = (m_history_head + history_size - m_history_count) % history_size;
    for (std::size_t i = 0; i < m_history_count; ++i)
        out.push_back(m_history[(start + i) % history_size]);
    return out;
}

void WeatherGatePanel::on_tool_frame()
{
    bool& opened = get_open_state();
    if (!opened)
        return;

    Sample(); // keep the history running while the window is open, even when collapsed
    if (!ImGui::Begin("Weather Gate", &opened, get_default_window_flags()))
    {
        ImGui::End();
        return;
    }

    if (!m_has_data)
    {
        ImGui::TextDisabled("No level / weather loaded.");
        ImGui::End();
        return;
    }

    const WeatherGateSnapshot& s = m_last;
    ImGui::Text("Weather        %s", s.weather.empty() ? "<unknown>" : s.weather.c_str());
    ImGui::Text("Rain density   %.3f", s.rain_density);
    ImGui::Separator();
    ImGui::Text("Hemi sky vis   %.3f", s.hemi_visibility);
    imgui::ItemHelp("Legacy hemi_cube value; polluted by dynamic lights indoors.");
    ImGui::Text("Sky probe      %.3f", s.sky_probe);
    imgui::ItemHelp("Upward sky-visibility raycast at the camera (interior rain gate).");
    ImGui::Text("Rain visible   %s", s.rain_visible ? "yes" : "no");
    ImGui::Text("Leaves visible %s", s.leaves_visible ? "yes" : "no");
    ImGui::Separator();
    ImGui::Text("Born attempts  %u", s.born_attempts);
    ImGui::Text("Born rejected  %u (%.1f%%)", s.born_rejected, 100.0f * RejectRatio(s));
    if (ImGui::Button("Reset counters"))
        m_source.ResetCounters();

    const std::vector<float> history = sky_probe_history();
    if (!history.empty())
    {
        ImGui::PlotLines("Sky probe", history.data(), static_cast<int>(history.size()), 0, nullptr, 0.0f, 1.0f,
                         ImVec2(0.0f, 60.0f));
    }
    ImGui::End();
}
} // namespace xray::devtools
