#pragma once

// L2 `devtools` (M3.6 #38): ImGui tool windows. `DevTool` is the legacy `xray::editor::ide_tool`
// without the `Device.editor()` singleton: the owner registers it explicitly with
// `IDevTools::RegisterTool` and the tool unregisters itself on destruction.
// Concrete panels read engine data only through injected interfaces.

#include "devtools/IALifeDebugDataSource.hpp"
#include "devtools/IRendererDebugHost.hpp"
#include "devtools/IWeatherDebugSource.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

struct ImGuiTextBuffer;

namespace xray::devtools
{
class IDevTools;

namespace detail
{
struct DevToolAccess; // registry bookkeeping, used by the IDevTools implementation only
}

class DevTool
{
public:
    DevTool() = default;
    virtual ~DevTool(); // unregisters from the owner
    DevTool(const DevTool&) = delete;
    DevTool& operator=(const DevTool&) = delete;

    virtual void on_tool_frame() = 0;
    virtual const char* tool_name() const = 0; // unique; also the ini section name

    bool& get_open_state() { return m_open; }
    bool is_open() const { return m_open; }
    void set_open(bool open) { m_open = open; }
    virtual bool is_active() const { return m_open; }

    IDevTools* owner() const { return m_owner; }
    int get_default_window_flags() const; // owner's flags; 0 when unregistered

    // ImGui ini persistence ("[OpenXRay][<tool_name>]" section, one line per setting).
    virtual void reset_settings() {}
    virtual void apply_setting(const char* /*line*/) {}
    virtual void apply_settings() {}
    virtual void save_settings(ImGuiTextBuffer* /*buffer*/) const {}
    virtual std::size_t estimate_settings_size() const { return 0; }

private:
    friend struct detail::DevToolAccess;
    IDevTools* m_owner = nullptr;
    bool m_open = false;
};

// Renderer Playground: frame stats, GL state + error ring, render-target picker, pipeline
// toggles, shader hot reload. Ported from the legacy-gl `RendererPlayground.cpp` over
// `IRendererDebugHost` (no `GEnv.Render`, no Apple-only FSEvents code).
class RendererPlayground final : public DevTool
{
public:
    enum class Tab : int
    {
        FrameStats,
        GLState,
        RTPicker,
        EventLog,
        PipelineToggles,
        HotReload,
        Count,
    };

    struct UVRect
    {
        float u0, v0, u1, v1;
    };

    explicit RendererPlayground(IRendererDebugHost& host) : m_host(host) {}

    void on_tool_frame() override;
    const char* tool_name() const override { return "Renderer Playground"; }

    void reset_settings() override;
    void apply_setting(const char* line) override;
    void save_settings(ImGuiTextBuffer* buffer) const override;
    std::size_t estimate_settings_size() const override { return 32; }

    Tab last_tab() const { return m_last_tab; }
    void select_render_target(std::string_view name) { m_selected_rt.assign(name); }
    const std::string& selected_render_target() const { return m_selected_rt; }
    // Selected target from a fresh host enumeration; nullptr when gone or none selected.
    const RenderTargetInfo* find_selected(const std::vector<RenderTargetInfo>& targets) const;
    bool flip_y() const { return m_flip_y; }
    void set_flip_y(bool flip) { m_flip_y = flip; }
    float preview_scale() const { return m_preview_scale; }

    // GL textures are bottom-up: flip_y shows them upright in ImGui.
    static UVRect PreviewUV(bool flip_y);

private:
    void DrawFrameStatsTab();
    void DrawGLStateTab();
    void DrawRTPickerTab();
    void DrawEventLogTab();
    void DrawPipelineTogglesTab();
    void DrawHotReloadTab();

    IRendererDebugHost& m_host;
    std::vector<RenderTargetInfo> m_targets;         // per-frame scratch
    std::vector<GLErrorEntry> m_errors;              // per-frame scratch
    std::vector<ShaderChangeEntry> m_shader_changes; // per-frame scratch
    std::string m_selected_rt;
    std::string m_status;
    Tab m_last_tab = Tab::FrameStats;
    float m_preview_scale = 0.25f;
    bool m_restore_tab = false; // LastTab came from the ini and is not shown yet
    bool m_flip_y = true;
};

// Weather Gate: rain / leaves gating at the camera (sky visibility, spawn rejections) + history.
class WeatherGatePanel final : public DevTool
{
public:
    static constexpr std::size_t history_size = 120;

    explicit WeatherGatePanel(IWeatherDebugSource& source) : m_source(source) {}

    void on_tool_frame() override;
    const char* tool_name() const override { return "Weather Gate"; }

    // Pulls one snapshot into the history ring; false when the source has no weather.
    bool Sample();
    const WeatherGateSnapshot& last() const { return m_last; }
    bool has_data() const { return m_has_data; }
    std::size_t history_count() const { return m_history_count; }
    // Oldest -> newest probe samples (`history_count()` values).
    std::vector<float> sky_probe_history() const;

    // born_rejected / born_attempts, 0 when nothing was attempted.
    static float RejectRatio(const WeatherGateSnapshot& snapshot);

private:
    IWeatherDebugSource& m_source;
    WeatherGateSnapshot m_last;
    std::array<float, history_size> m_history{};
    std::size_t m_history_head = 0;
    std::size_t m_history_count = 0;
    bool m_has_data = false;
};

// A-Life Inspector: simulator summary + filterable object table.
class ALifeInspector final : public DevTool
{
public:
    explicit ALifeInspector(IALifeDebugDataSource& source) : m_source(source) {}

    void on_tool_frame() override;
    const char* tool_name() const override { return "A-Life Inspector"; }

    void set_filter(std::string_view filter) { m_filter.assign(filter); }
    void set_online_only(bool online_only) { m_online_only = online_only; }
    // Re-enumerates the source and applies the filter; returns the visible row count.
    std::size_t Refresh();
    const std::vector<const ALifeObjectInfo*>& visible() const { return m_visible; }

    // Case-insensitive ASCII substring match on name or section (empty needle = all).
    static void Filter(const std::vector<ALifeObjectInfo>& objects, std::string_view needle, bool online_only,
                       std::vector<const ALifeObjectInfo*>& out);

private:
    IALifeDebugDataSource& m_source;
    std::vector<ALifeObjectInfo> m_objects;
    std::vector<const ALifeObjectInfo*> m_visible;
    std::string m_filter;
    double m_last_refresh = -1.0; // ImGui::GetTime() of the last Refresh in on_tool_frame
    bool m_online_only = false;
    static constexpr double refresh_period = 0.5; // seconds
};
} // namespace xray::devtools

namespace xray::editor
{
// Legacy name kept for the `xrEngine` tools that move onto devtools in M3.6 part 2.
using ide_tool = devtools::DevTool;
} // namespace xray::editor
