// Renderer Playground (M3.6 #38), ported from the legacy-gl `RendererPlayground.cpp`: same tabs,
// data through `IRendererDebugHost` instead of `GEnv.Render` / `Device`, hot reload through the
// host instead of the Apple-only FSEvents shim.

#include "devtools/DevPanels.hpp"
#include "devtools/ImGuiHelpers.hpp"

#include <imgui.h>

#include <algorithm>
#include <cinttypes>
#include <cstdio>

namespace xray::devtools
{
void GLErrorRing::Push(std::uint32_t error, const char* expr, const char* file, int line, std::uint32_t frame) noexcept
{
    const std::scoped_lock lock(m_lock);
    m_entries[m_head % capacity] = GLErrorEntry{frame, error, expr, file, line};
    m_head = (m_head + 1) % capacity;
    ++m_total;
}

void GLErrorRing::Clear() noexcept
{
    const std::scoped_lock lock(m_lock);
    m_head = 0;
    m_total = 0;
}

std::uint32_t GLErrorRing::Total() const noexcept
{
    const std::scoped_lock lock(m_lock);
    return m_total;
}

std::uint32_t GLErrorRing::Size() const noexcept
{
    const std::scoped_lock lock(m_lock);
    return std::min(m_total, capacity);
}

std::uint32_t GLErrorRing::Snapshot(std::vector<GLErrorEntry>& out) const
{
    const std::scoped_lock lock(m_lock);
    const std::uint32_t count = std::min(m_total, capacity);
    out.clear();
    out.reserve(count);
    // m_head is the next write slot, so the oldest held entry sits `count` slots behind it.
    const std::uint32_t start = (m_head + capacity - count) % capacity;
    for (std::uint32_t i = 0; i < count; ++i)
        out.push_back(m_entries[(start + i) % capacity]);
    return m_total;
}

RendererPlayground::UVRect RendererPlayground::PreviewUV(bool flip_y)
{
    return flip_y ? UVRect{0.0f, 1.0f, 1.0f, 0.0f} : UVRect{0.0f, 0.0f, 1.0f, 1.0f};
}

const RenderTargetInfo* RendererPlayground::find_selected(const std::vector<RenderTargetInfo>& targets) const
{
    if (m_selected_rt.empty())
        return nullptr;
    const auto it = std::find_if(targets.begin(), targets.end(),
                                 [this](const RenderTargetInfo& rt) { return rt.name == m_selected_rt; });
    return it != targets.end() ? &*it : nullptr;
}

void RendererPlayground::on_tool_frame()
{
    bool& opened = get_open_state();
    if (!opened)
        return;

    if (!ImGui::Begin("Renderer Playground", &opened, get_default_window_flags()))
    {
        ImGui::End();
        return;
    }
    ImGui::Text("Renderer: %s", m_host.GetRendererName());

    struct TabDef
    {
        const char* label;
        Tab tab;
        void (RendererPlayground::*draw)();
    };
    static constexpr TabDef tabs[] = {
        {"Frame Stats", Tab::FrameStats, &RendererPlayground::DrawFrameStatsTab},
        {"GL State", Tab::GLState, &RendererPlayground::DrawGLStateTab},
        {"RT Picker", Tab::RTPicker, &RendererPlayground::DrawRTPickerTab},
        {"Event Log", Tab::EventLog, &RendererPlayground::DrawEventLogTab},
        {"Pipeline Toggles", Tab::PipelineToggles, &RendererPlayground::DrawPipelineTogglesTab},
        {"Hot Reload", Tab::HotReload, &RendererPlayground::DrawHotReloadTab},
    };
    if (ImGui::BeginTabBar("##playground_tabs"))
    {
        for (const TabDef& def : tabs)
        {
            // Restore the persisted tab (ini) until the tab bar shows it, then follow clicks.
            const bool restoring = m_restore_tab && def.tab == m_last_tab;
            if (ImGui::BeginTabItem(def.label, nullptr, restoring ? ImGuiTabItemFlags_SetSelected : 0))
            {
                if (!m_restore_tab || restoring)
                {
                    m_last_tab = def.tab;
                    m_restore_tab = false;
                }
                (this->*def.draw)();
                ImGui::EndTabItem();
            }
        }
        ImGui::EndTabBar();
    }
    ImGui::End();
}

void RendererPlayground::DrawFrameStatsTab()
{
    const RendererFrameStats stats = m_host.GetFrameStats();
    ImGui::TextUnformatted("Per-frame counters");
    ImGui::Separator();
    ImGui::Text("FPS        %6.1f", stats.fps);
    ImGui::Text("RenderFPS  %6.1f", stats.render_fps);
    ImGui::Text("TPS        %6.1f", stats.tps);
    ImGui::Spacing();
    ImGui::TextUnformatted("Backend draw counters (previous frame)");
    ImGui::Separator();
    ImGui::Text("Draw calls %u", stats.draw_calls);
    ImGui::Text("Vertices   %u", stats.vertices);
    ImGui::Text("Polygons   %u", stats.polygons);
}

void RendererPlayground::DrawGLStateTab()
{
    const RendererGLState state = m_host.GetGLState();
    ImGui::TextUnformatted("Current GL bindings");
    ImGui::Separator();
    ImGui::Text("VAO          %u", state.vao);
    ImGui::Text("Program      %u", state.program);
    ImGui::Text("Draw FBO     %u", state.draw_fbo);
    ImGui::Text("Read FBO     %u", state.read_fbo);
    ImGui::Spacing();
    ImGui::TextDisabled("Sampled via glGetIntegerv at panel-draw time.");
}

void RendererPlayground::DrawRTPickerTab()
{
    m_targets.clear();
    m_host.EnumerateRenderTargets(m_targets);
    if (m_targets.empty())
    {
        ImGui::TextDisabled("No render targets registered yet.");
        return;
    }

    ImGui::Text("%zu render targets", m_targets.size());
    ImGui::Separator();
    ImGui::SliderFloat("Preview scale", &m_preview_scale, 0.05f, 1.0f, "%.2f");
    ImGui::SameLine();
    ImGui::Checkbox("Flip Y", &m_flip_y);
    imgui::ItemHelp("GL render targets are stored bottom-up; flip shows them upright.");

    ImGui::BeginChild("##rt_list", ImVec2(260, 0), ImGuiChildFlags_Borders);
    for (const RenderTargetInfo& rt : m_targets)
    {
        if (ImGui::Selectable(rt.name.c_str(), rt.name == m_selected_rt))
            m_selected_rt = rt.name;
    }
    ImGui::EndChild();

    ImGui::SameLine();
    ImGui::BeginChild("##rt_preview", ImVec2(0, 0), ImGuiChildFlags_Borders);
    if (const RenderTargetInfo* sel = find_selected(m_targets))
    {
        ImGui::Text("Name:     %s", sel->name.c_str());
        ImGui::Text("Size:     %ux%u", sel->width, sel->height);
        ImGui::Text("Color id: %" PRIu64 "%s", sel->color_texture, sel->has_color ? "" : " (none)");
        ImGui::Text("Depth id: %" PRIu64 "%s", sel->depth_texture, sel->has_depth ? "" : " (none)");

        const ImVec2 size(static_cast<float>(sel->width) * m_preview_scale,
                          static_cast<float>(sel->height) * m_preview_scale);
        const UVRect uv = PreviewUV(m_flip_y);
        if (sel->has_color && sel->color_texture)
        {
            ImGui::Spacing();
            ImGui::TextUnformatted("Color");
            ImGui::Image(ImTextureRef(static_cast<ImTextureID>(sel->color_texture)), size, ImVec2(uv.u0, uv.v0),
                         ImVec2(uv.u1, uv.v1));
        }
        if (sel->has_depth && sel->depth_texture)
        {
            ImGui::Spacing();
            ImGui::TextUnformatted("Depth (red channel = depth)");
            ImGui::Image(ImTextureRef(static_cast<ImTextureID>(sel->depth_texture)), size, ImVec2(uv.u0, uv.v0),
                         ImVec2(uv.u1, uv.v1));
        }
    }
    else
        ImGui::TextDisabled("Pick a render target on the left.");
    ImGui::EndChild();
}

void RendererPlayground::DrawEventLogTab()
{
    GLErrorRing* ring = m_host.GetGLErrorRing();
    if (!ring)
    {
        ImGui::TextDisabled("This backend does not capture GL errors.");
        return;
    }
    const std::uint32_t total = ring->Snapshot(m_errors);
    ImGui::Text("GL errors captured: %u total, last %zu shown", total, m_errors.size());
    if (total > GLErrorRing::capacity)
        ImGui::Text("(ring buffer wrapped %u times)", total / GLErrorRing::capacity);
    if (ImGui::Button("Clear"))
        ring->Clear();
    ImGui::Separator();

    if (m_errors.empty())
    {
        ImGui::TextDisabled("No GL errors yet. CHK_GL pushes here when glGetError != 0.");
        return;
    }
    if (ImGui::BeginTable("##glerrors", 4, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY))
    {
        ImGui::TableSetupColumn("frame");
        ImGui::TableSetupColumn("err");
        ImGui::TableSetupColumn("expr");
        ImGui::TableSetupColumn("at");
        ImGui::TableHeadersRow();
        for (const GLErrorEntry& e : m_errors)
        {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::Text("%u", e.frame);
            ImGui::TableSetColumnIndex(1);
            ImGui::Text("0x%X", e.error);
            ImGui::TableSetColumnIndex(2);
            ImGui::TextUnformatted(e.expr ? e.expr : "<null>");
            ImGui::TableSetColumnIndex(3);
            ImGui::Text("%s:%d", e.file ? e.file : "<null>", e.line);
        }
        ImGui::EndTable();
    }
}

void RendererPlayground::DrawPipelineTogglesTab()
{
    RendererDebugToggles* t = m_host.GetDebugToggles();
    if (!t)
    {
        ImGui::TextDisabled("This backend exposes no pipeline toggles.");
        return;
    }
    ImGui::TextUnformatted("Gate pipeline stages off to localise visual bugs.");
    ImGui::TextDisabled("Not persisted: they reset on engine restart.");
    ImGui::Separator();
    ImGui::Checkbox("Sun shadows (DEFER_SUN block)", &t->shadows);
    imgui::ItemHelp("off = no shadow cascades and no direct sun contribution.");
    ImGui::Checkbox("Occlusion queries", &t->occlusion);
    imgui::ItemHelp("off = light visibility tests skipped; all lights flow as 'normal'.");
    ImGui::Checkbox("Details / grass", &t->details);
    ImGui::Checkbox("Wallmarks (decals)", &t->wallmarks);
    ImGui::Checkbox("Lights (point + spot)", &t->lights);
    ImGui::Spacing();
    if (ImGui::Button("Reset all to on"))
        *t = RendererDebugToggles{};
}

void RendererPlayground::DrawHotReloadTab()
{
    if (!m_host.SupportsShaderHotReload())
    {
        ImGui::TextDisabled("This backend has no shader hot reload.");
        return;
    }
    m_host.GetShaderChanges(m_shader_changes);
    ImGui::TextWrapped("Shader source changes reported by the backend file watcher. 'Reload shaders' "
                       "asks the backend to recompile; the disk cache lives at:");
    const std::string cache = m_host.GetShaderCachePath();
    ImGui::TextUnformatted(cache.empty() ? "<unknown>" : cache.c_str());
    if (ImGui::Button("Reload shaders"))
        m_status = m_host.RequestShaderReload() ? "reload requested" : "reload refused by backend";
    ImGui::SameLine();
    if (ImGui::Button("Clear list"))
        m_host.ClearShaderChanges();
    if (!m_status.empty())
        ImGui::TextDisabled("%s", m_status.c_str());
    ImGui::Separator();

    if (m_shader_changes.empty())
    {
        ImGui::TextDisabled("No changes since the watcher started.");
        return;
    }
    if (ImGui::BeginTable("##hotreload", 2, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY))
    {
        ImGui::TableSetupColumn("when (epoch s)");
        ImGui::TableSetupColumn("path");
        ImGui::TableHeadersRow();
        for (const ShaderChangeEntry& e : m_shader_changes)
        {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::Text("%" PRIu64, e.timestamp);
            ImGui::TableSetColumnIndex(1);
            ImGui::TextUnformatted(e.path.c_str());
        }
        ImGui::EndTable();
    }
}

void RendererPlayground::reset_settings()
{
    set_open(false);
    m_last_tab = Tab::FrameStats;
    m_restore_tab = false;
    m_flip_y = true;
}

void RendererPlayground::apply_setting(const char* line)
{
    if (!line)
        return;
    int v = 0;
    if (std::sscanf(line, "Open=%d", &v) == 1)
        set_open(v != 0);
    else if (std::sscanf(line, "LastTab=%d", &v) == 1 && v >= 0 && v < static_cast<int>(Tab::Count))
    {
        m_last_tab = static_cast<Tab>(v);
        m_restore_tab = true;
    }
    else if (std::sscanf(line, "FlipY=%d", &v) == 1)
        m_flip_y = v != 0;
}

void RendererPlayground::save_settings(ImGuiTextBuffer* buffer) const
{
    if (!buffer)
        return;
    buffer->appendf("Open=%d\n", is_open() ? 1 : 0);
    buffer->appendf("LastTab=%d\n", static_cast<int>(m_last_tab));
    buffer->appendf("FlipY=%d\n", m_flip_y ? 1 : 0);
}
} // namespace xray::devtools
