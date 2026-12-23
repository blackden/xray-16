// L2 `devtools` (M3.6 #38): the `IDevTools` service. ImGui context, Hidden / Full / Light state
// machine, explicit tool registry and the ImGui platform layer (clipboard, IME, cursor, mouse
// capture, multi-viewport OS windows) over `IDevToolsHost`. Ported from xrEngine
// `Device_imgui.cpp` + `editor_base.cpp` + `editor_base_input.cpp` without SDL, `Device`,
// `Console`, `pInput` or action bindings: L3 feeds `DevInputEvent`s and owns the key bindings.

#include "devtools/BuildInfo.hpp"
#include "devtools/DevPanels.hpp"
#include "devtools/IDevTools.hpp"
#include "devtools/ImGuiHelpers.hpp"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <bitset>
#include <cfloat>
#include <cinttypes>
#include <cstring>

namespace xray::devtools
{
namespace detail
{
struct DevToolAccess
{
    static void SetOwner(DevTool& tool, IDevTools* owner) { tool.m_owner = owner; }
};
} // namespace detail

const char* DevToolsStateName(DevToolsState state) noexcept
{
    switch (state)
    {
    case DevToolsState::Hidden:
        return "Hidden";
    case DevToolsState::Full:
        return "Full";
    case DevToolsState::Light:
        return "Light";
    }
    return "Unknown";
}

DevTool::~DevTool()
{
    if (m_owner)
        m_owner->UnregisterTool(*this);
}

int DevTool::get_default_window_flags() const
{
    return m_owner ? m_owner->GetDefaultWindowFlags() : 0;
}

namespace
{
// Secondary OS window behind one ImGui viewport (PlatformUserData). The main viewport has none:
// its window belongs to the host.
struct ViewportWindow
{
    std::unique_ptr<platform::IWindow> window;
};

platform::IWindow* window_of(const ImGuiViewport* viewport)
{
    return viewport ? static_cast<platform::IWindow*>(viewport->PlatformHandle) : nullptr;
}

int to_int(float v)
{
    return static_cast<int>(v);
}

// SDL3 scancode range: keyboard codes below MOUSE_INVALID (`platform/InputCodes.hpp`).
constexpr std::size_t key_count = MOUSE_INVALID;
constexpr int first_modifier_key = 224; // SDL_SCANCODE_LCTRL .. SDL_SCANCODE_RGUI (231)
constexpr int last_modifier_key = 231;

class DevToolsService final : public IDevTools
{
public:
    DevToolsService() = default;
    ~DevToolsService() override;
    DevToolsService(const DevToolsService&) = delete;
    DevToolsService& operator=(const DevToolsService&) = delete;

    bool Initialize(IDevToolsHost& host, const DevToolsDesc& desc) override;
    void Shutdown() override;
    bool IsInitialized() const override { return m_ctx != nullptr; }
    ImGuiContext* GetImGuiContext() const override { return m_ctx; }

    void BeginFrame(const DevFrameInfo& frame) override;
    void DrawTools() override;
    void EndFrame() override;
    std::uint64_t GetFrameCount() const override { return m_frame_count; }

    DevToolsState GetState() const override { return m_state; }
    void SetState(DevToolsState state) override;
    void SwitchToNextState() override;

    bool HandleInput(const DevInputEvent& event) override;
    void OnAppActivate(bool active) override;

    void RegisterTool(DevTool& tool) override;
    void UnregisterTool(DevTool& tool) override;
    std::size_t GetToolCount() const override { return m_tools.size(); }
    DevTool* FindTool(const char* name) const override;
    bool IsAnyToolOpen() const override;
    int GetDefaultWindowFlags() const override;

    const TraceRing& GetTraceRing() const override { return m_trace; }

private:
    static DevToolsService* FromContext(ImGuiContext* ctx);
    static DevToolsService* FromCurrentContext();

    void InstallPlatformIO();
    void InstallViewportCallbacks(ImGuiPlatformIO& platform_io);
    void InstallSettingsHandler();
    bool UpdateMonitors();

    void UpdateMouseData();
    void UpdateMouseCursor();
    void UpdateTextInput(bool force_disable);
    void SetMouseCapture(bool capture);
    void ReleaseInput(); // leaving Full: text input, capture, held keys / buttons
    bool IsModifierHeld(ImGuiKey mod) const;
    ImGuiViewport* FindViewportByWindowId(std::uint32_t id) const;

    void SortToolsIfNeeded();
    void DrawMainMenu();
    void DrawTraceLog();

    IDevToolsHost* m_host = nullptr;
    ImGuiContext* m_ctx = nullptr;
    DevToolsDesc m_desc; // owns the ini / log path strings ImGuiIO points to
    std::vector<DevTool*> m_tools;
    TraceRing m_trace;
    TraceRing* m_prev_sink = nullptr;
    std::vector<TraceEntry> m_trace_scratch;
    std::string m_clipboard; // Platform_GetClipboardTextFn result, valid until the next call
    std::string m_build_version;
    std::bitset<key_count> m_keys_down;
    std::uint64_t m_frame_count = 0;
    std::uint32_t m_mouse_buttons = 0; // bit per ImGuiMouseButton
    std::uint32_t m_mouse_window_id = 0;
    int m_mouse_last_leave_frame = 0;
    DevToolsState m_state = DevToolsState::Hidden;
    bool m_in_frame = false;
    bool m_viewports = false;
    bool m_mouse_captured = false;
    bool m_text_input = false;
    bool m_tools_dirty = false;
    bool m_show_trace = false;
    bool m_show_demo = false;
    bool m_show_metrics = false;
};

DevToolsService::~DevToolsService()
{
    Shutdown();
    // Shutdown() restores the sink only with a live context; never leave g_sink at a dead m_trace.
    if (GetTraceSink() == &m_trace)
        SetTraceSink(m_prev_sink);
    for (DevTool* tool : m_tools)
        detail::DevToolAccess::SetOwner(*tool, nullptr);
    m_tools.clear();
}

DevToolsService* DevToolsService::FromContext(ImGuiContext* ctx)
{
    return ctx ? static_cast<DevToolsService*>(ImGui::GetIO(ctx).BackendPlatformUserData) : nullptr;
}

DevToolsService* DevToolsService::FromCurrentContext()
{
    return FromContext(ImGui::GetCurrentContext());
}

bool DevToolsService::Initialize(IDevToolsHost& host, const DevToolsDesc& desc)
{
    if (m_ctx)
        return false;

    IMGUI_CHECKVERSION();
    m_host = &host;
    m_desc = desc;
    m_ctx = ImGui::CreateContext();
    ImGui::SetCurrentContext(m_ctx);

    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    if (m_desc.docking)
        io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    io.ConfigNavMoveSetMousePos = true;
    io.IniFilename = m_desc.ini_path.empty() ? nullptr : m_desc.ini_path.c_str();
    io.LogFilename = m_desc.log_path.empty() ? nullptr : m_desc.log_path.c_str();
    io.BackendPlatformName = "OpenXRay devtools";
    io.BackendPlatformUserData = this;

    io.ConfigDebugIsDebuggerPresent = xrDebug::DebuggerIsPresent();
    io.ConfigErrorRecoveryEnableAssert = m_desc.debug_checks;
    io.ConfigErrorRecoveryEnableTooltip = m_desc.debug_checks;
    io.ConfigDebugHighlightIdConflicts = m_desc.debug_checks;

    io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
    if (host.GetInput())
        io.BackendFlags |= ImGuiBackendFlags_HasMouseCursors | ImGuiBackendFlags_HasSetMousePos;

    InstallPlatformIO();
    InstallSettingsHandler();

    m_prev_sink = SetTraceSink(&m_trace);
    m_build_version = GetBuildVersionString();
    return true;
}

void DevToolsService::Shutdown()
{
    if (!m_ctx)
        return;

    ImGui::SetCurrentContext(m_ctx);
    if (m_in_frame)
    {
        ImGui::EndFrame(); // a frame left open by the caller
        m_in_frame = false;
    }
    ReleaseInput();
    if (m_viewports)
        ImGui::DestroyPlatformWindows();
    ImGuiViewport* main_viewport = ImGui::GetMainViewport();
    main_viewport->PlatformHandle = nullptr;
    main_viewport->PlatformHandleRaw = nullptr;

    if (GetTraceSink() == &m_trace)
        SetTraceSink(m_prev_sink);
    m_prev_sink = nullptr;

    // Platform backend shutdown, as ImGui::Shutdown expects ("Forgot to shutdown Platform backend?").
    ImGuiIO& io = ImGui::GetIO();
    io.BackendPlatformName = nullptr;
    io.BackendPlatformUserData = nullptr;
    io.BackendFlags &= ~(ImGuiBackendFlags_HasGamepad | ImGuiBackendFlags_HasMouseCursors |
                         ImGuiBackendFlags_HasSetMousePos | ImGuiBackendFlags_PlatformHasViewports);

    // Saves the ini through the settings handler: the tools are still registered here.
    ImGui::DestroyContext(m_ctx);
    m_ctx = nullptr;
    m_host = nullptr;
    m_viewports = false;
    m_clipboard.clear();
    m_state = DevToolsState::Hidden; // no host to notify any more
}

void DevToolsService::InstallPlatformIO()
{
    ImGuiPlatformIO& platform_io = ImGui::GetPlatformIO();

    platform_io.Platform_SetClipboardTextFn = [](ImGuiContext* ctx, const char* text)
    {
        if (DevToolsService* self = FromContext(ctx); self && self->m_host)
            self->m_host->SetClipboardText(text ? text : "");
    };
    platform_io.Platform_GetClipboardTextFn = [](ImGuiContext* ctx) -> const char*
    {
        DevToolsService* self = FromContext(ctx);
        if (!self || !self->m_host || !self->m_host->GetClipboardText(self->m_clipboard))
            return nullptr;
        return self->m_clipboard.c_str();
    };
    platform_io.Platform_SetImeDataFn = [](ImGuiContext* ctx, ImGuiViewport* viewport, ImGuiPlatformImeData* data)
    {
        DevToolsService* self = FromContext(ctx);
        if (!self || !self->m_host || !data || !data->WantVisible)
            return;
        platform::IInput* input = self->m_host->GetInput();
        platform::IWindow* window = window_of(viewport);
        if (!window)
            window = self->m_host->GetMainWindow(); // viewports off: the main window has the focus
        if (!input || !window)
            return;
        const ImVec2 origin = viewport ? viewport->Pos : ImVec2(0.0f, 0.0f);
        input->SetTextInputArea(*window, to_int(data->InputPos.x - origin.x), to_int(data->InputPos.y - origin.y), 1,
                                to_int(data->InputLineHeight), 0);
    };

    platform::IWindow* main_window = m_host->GetMainWindow();
    ImGuiViewport* main_viewport = ImGui::GetMainViewport();
    main_viewport->PlatformHandle = main_window;
    main_viewport->PlatformHandleRaw = main_window ? main_window->GetNativeHandle() : nullptr;

    m_viewports =
        m_desc.viewports && m_host->SupportsViewports() && main_window && m_host->GetInput() && UpdateMonitors();
    if (!m_viewports)
        return;

    InstallViewportCallbacks(platform_io);
    ImGuiIO& io = ImGui::GetIO();
    io.BackendFlags |= ImGuiBackendFlags_PlatformHasViewports;
    // Effective only once the renderer sets ImGuiBackendFlags_RendererHasViewports (L3).
    io.ConfigFlags |= ImGuiConfigFlags_ViewportsEnable;
}

void DevToolsService::InstallViewportCallbacks(ImGuiPlatformIO& platform_io)
{
    platform_io.Platform_CreateWindow = [](ImGuiViewport* viewport)
    {
        DevToolsService* self = FromCurrentContext();
        if (!self || !self->m_host)
            return;

        platform::WindowDesc desc;
        desc.title = "OpenXRay devtools";
        desc.width = std::max(1, to_int(viewport->Size.x));
        desc.height = std::max(1, to_int(viewport->Size.y));
        desc.opengl = true;
        desc.hidden = true; // ImGui shows it after the first SetWindowPos / Size / Title
        desc.borderless = (viewport->Flags & ImGuiViewportFlags_NoDecoration) != 0;
        desc.resizable = !desc.borderless;
        desc.skip_taskbar = (viewport->Flags & ImGuiViewportFlags_NoTaskBarIcon) != 0;
        desc.always_on_top = (viewport->Flags & ImGuiViewportFlags_TopMost) != 0;

        std::unique_ptr<platform::IWindow> window = self->m_host->CreateViewportWindow(desc);
        if (!window)
            return; // the viewport stays without an OS window; every callback checks for it
        window->SetPosition(to_int(viewport->Pos.x), to_int(viewport->Pos.y));
        if (viewport->ParentViewportId)
        {
            if (platform::IWindow* parent = window_of(ImGui::FindViewportByID(viewport->ParentViewportId)))
                window->SetParent(parent);
        }

        auto* data = new ViewportWindow{std::move(window)};
        viewport->PlatformUserData = data;
        viewport->PlatformHandle = data->window.get();
        viewport->PlatformHandleRaw = data->window->GetNativeHandle();
    };
    platform_io.Platform_DestroyWindow = [](ImGuiViewport* viewport)
    {
        // Main viewport: no PlatformUserData, the host keeps its window.
        delete static_cast<ViewportWindow*>(viewport->PlatformUserData);
        viewport->PlatformUserData = nullptr;
        viewport->PlatformHandle = nullptr;
        viewport->PlatformHandleRaw = nullptr;
    };
    platform_io.Platform_ShowWindow = [](ImGuiViewport* viewport)
    {
        if (platform::IWindow* window = window_of(viewport))
            window->Show();
    };
    platform_io.Platform_SetWindowPos = [](ImGuiViewport* viewport, ImVec2 pos)
    {
        if (platform::IWindow* window = window_of(viewport))
            window->SetPosition(to_int(pos.x), to_int(pos.y));
    };
    platform_io.Platform_GetWindowPos = [](ImGuiViewport* viewport)
    {
        int x = 0, y = 0;
        if (const platform::IWindow* window = window_of(viewport))
            window->GetPosition(x, y);
        return ImVec2(static_cast<float>(x), static_cast<float>(y));
    };
    platform_io.Platform_SetWindowSize = [](ImGuiViewport* viewport, ImVec2 size)
    {
        if (platform::IWindow* window = window_of(viewport))
            window->SetSize(std::max(1, to_int(size.x)), std::max(1, to_int(size.y)));
    };
    platform_io.Platform_GetWindowSize = [](ImGuiViewport* viewport)
    {
        int w = 0, h = 0;
        if (const platform::IWindow* window = window_of(viewport))
            window->GetSize(w, h);
        return ImVec2(static_cast<float>(w), static_cast<float>(h));
    };
    platform_io.Platform_GetWindowFramebufferScale = [](ImGuiViewport* viewport)
    {
        const platform::IWindow* window = window_of(viewport);
        const float density = window ? window->GetPixelDensity() : 1.0f;
        const float scale = density > 0.0f ? density : 1.0f;
        return ImVec2(scale, scale);
    };
    platform_io.Platform_SetWindowFocus = [](ImGuiViewport* viewport)
    {
        if (platform::IWindow* window = window_of(viewport))
            window->Raise();
    };
    platform_io.Platform_GetWindowFocus = [](ImGuiViewport* viewport)
    {
        const platform::IWindow* window = window_of(viewport);
        return window && window->HasInputFocus();
    };
    platform_io.Platform_GetWindowMinimized = [](ImGuiViewport* viewport)
    {
        const platform::IWindow* window = window_of(viewport);
        return window && window->IsMinimized();
    };
    platform_io.Platform_SetWindowTitle = [](ImGuiViewport* viewport, const char* title)
    {
        if (platform::IWindow* window = window_of(viewport))
            window->SetTitle(title ? title : "");
    };
    platform_io.Platform_SetWindowAlpha = [](ImGuiViewport* viewport, float alpha)
    {
        if (platform::IWindow* window = window_of(viewport))
            window->SetOpacity(alpha);
    };
    platform_io.Platform_RenderWindow = [](ImGuiViewport* viewport, void*)
    {
        if (platform::IWindow* window = window_of(viewport))
            window->MakeCurrent(true);
    };
    platform_io.Platform_SwapBuffers = [](ImGuiViewport* viewport, void*)
    {
        if (platform::IWindow* window = window_of(viewport))
            window->SwapBuffers();
    };
}

bool DevToolsService::UpdateMonitors()
{
    ImGuiPlatformIO& platform_io = ImGui::GetPlatformIO();
    platform_io.Monitors.resize(0);
    for (const platform::DisplayInfo& display : m_host->GetDisplays())
    {
        ImGuiPlatformMonitor monitor;
        monitor.MainPos = monitor.WorkPos = ImVec2(static_cast<float>(display.x), static_cast<float>(display.y));
        monitor.MainSize = monitor.WorkSize =
            ImVec2(static_cast<float>(display.width), static_cast<float>(display.height));
        monitor.DpiScale = display.desktop.pixel_density > 0.0f ? display.desktop.pixel_density : 1.0f;
        monitor.PlatformHandle = reinterpret_cast<void*>(static_cast<std::uintptr_t>(display.id));
        platform_io.Monitors.push_back(monitor);
    }
    return !platform_io.Monitors.empty();
}

void DevToolsService::InstallSettingsHandler()
{
    // "[OpenXRay][<tool_name>]" sections in the ImGui ini, one line per setting.
    ImGuiSettingsHandler handler;
    handler.TypeName = "OpenXRay";
    handler.TypeHash = ImHashStr("OpenXRay");
    handler.UserData = this;
    handler.ClearAllFn = [](ImGuiContext*, ImGuiSettingsHandler* h)
    {
        for (DevTool* tool : static_cast<DevToolsService*>(h->UserData)->m_tools)
            tool->reset_settings();
    };
    handler.ReadOpenFn = [](ImGuiContext*, ImGuiSettingsHandler* h, const char* name) -> void*
    {
        for (DevTool* tool : static_cast<DevToolsService*>(h->UserData)->m_tools)
        {
            if (std::strcmp(tool->tool_name(), name) == 0)
            {
                tool->reset_settings(); // clear the previous entry when recycling
                return tool;
            }
        }
        return nullptr;
    };
    handler.ReadLineFn = [](ImGuiContext*, ImGuiSettingsHandler*, void* entry, const char* line)
    {
        if (entry)
            static_cast<DevTool*>(entry)->apply_setting(line);
    };
    // Tools apply settings line by line; ApplyAll is a hook for tools that batch them.
    handler.ApplyAllFn = [](ImGuiContext*, ImGuiSettingsHandler* h)
    {
        for (DevTool* tool : static_cast<DevToolsService*>(h->UserData)->m_tools)
            tool->apply_settings();
    };
    handler.WriteAllFn = [](ImGuiContext*, ImGuiSettingsHandler* h, ImGuiTextBuffer* buffer)
    {
        const auto& tools = static_cast<DevToolsService*>(h->UserData)->m_tools;
        std::size_t estimate = 0;
        for (const DevTool* tool : tools)
            estimate += std::strlen(tool->tool_name()) + 16 + tool->estimate_settings_size();
        buffer->reserve(buffer->size() + static_cast<int>(estimate));
        for (const DevTool* tool : tools)
        {
            buffer->appendf("[%s][%s]\n", h->TypeName, tool->tool_name());
            tool->save_settings(buffer);
            buffer->append("\n");
        }
    };
    ImGui::AddSettingsHandler(&handler);
}

void DevToolsService::BeginFrame(const DevFrameInfo& frame)
{
    if (!m_ctx)
        return;
    ImGui::SetCurrentContext(m_ctx);
    if (m_in_frame)
        ImGui::EndFrame(); // BeginFrame twice: close the abandoned frame first

    ImGuiIO& io = ImGui::GetIO();
    io.DeltaTime = frame.delta_time > 0.0f ? frame.delta_time : 1.0e-4f;

    platform::IWindow* main_window = m_host->GetMainWindow();
    int width = frame.display_width;
    int height = frame.display_height;
    if ((width <= 0 || height <= 0) && main_window)
        main_window->GetSize(width, height);
    io.DisplaySize = ImVec2(static_cast<float>(std::max(width, 0)), static_cast<float>(std::max(height, 0)));

    float scale = frame.framebuffer_scale;
    if (scale <= 0.0f && main_window)
        scale = main_window->GetPixelDensity();
    if (scale <= 0.0f)
        scale = 1.0f;
    io.DisplayFramebufferScale = ImVec2(scale, scale);

    if (m_state == DevToolsState::Full)
    {
        UpdateMouseData();
        UpdateMouseCursor();
    }

    ImGui::NewFrame();
    m_in_frame = true;

    if (m_state == DevToolsState::Full)
        UpdateTextInput(false);
}

void DevToolsService::DrawTools()
{
    if (!m_in_frame || m_state == DevToolsState::Hidden)
        return;
    ImGui::SetCurrentContext(m_ctx);

    if (m_state == DevToolsState::Full)
        DrawMainMenu();

    // Index loop: a tool may (un)register tools from on_tool_frame.
    for (std::size_t i = 0; i < m_tools.size(); ++i)
        m_tools[i]->on_tool_frame();

    if (m_show_trace)
        DrawTraceLog();
#ifndef MASTER_GOLD
    if (m_show_demo)
        ImGui::ShowDemoWindow(&m_show_demo);
    if (m_show_metrics)
        ImGui::ShowMetricsWindow(&m_show_metrics);
#endif

    // Double click on empty space switches the state, like the legacy editor.
    if (m_state == DevToolsState::Full && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) &&
        !ImGui::IsWindowFocused(ImGuiFocusedFlags_AnyWindow) && !ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow))
    {
        SwitchToNextState();
    }
}

void DevToolsService::EndFrame()
{
    if (!m_in_frame)
        return;
    ImGui::SetCurrentContext(m_ctx);
    ImGui::Render();
    m_in_frame = false;
    if (m_viewports && (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable))
        ImGui::UpdatePlatformWindows();
    ++m_frame_count;
}

void DevToolsService::SetState(DevToolsState state)
{
    if (m_state == state)
        return;
    const DevToolsState previous = m_state;
    m_state = state;

    if (previous == DevToolsState::Full)
        ReleaseInput();
    if (state == DevToolsState::Full && m_host)
    {
        // The click that focuses an OS window also reaches ImGui (drag a tool right away).
        if (platform::IInput* input = m_host->GetInput())
            input->SetMouseFocusClickthrough(true);
    }
    if (m_host)
        m_host->OnDevToolsStateChanged(state);
}

void DevToolsService::SwitchToNextState()
{
    switch (m_state)
    {
    case DevToolsState::Hidden:
        SetState(DevToolsState::Full);
        break;
    case DevToolsState::Full:
        SetState(IsAnyToolOpen() ? DevToolsState::Light : DevToolsState::Hidden);
        break;
    case DevToolsState::Light:
        SetState(DevToolsState::Hidden);
        break;
    }
}

bool DevToolsService::IsModifierHeld(ImGuiKey mod) const
{
    for (int key = first_modifier_key; key <= last_modifier_key; ++key)
    {
        if (m_keys_down.test(static_cast<std::size_t>(key)) && imgui::XrKeyToImGuiMod(key) == mod)
            return true;
    }
    return false;
}

ImGuiViewport* DevToolsService::FindViewportByWindowId(std::uint32_t id) const
{
    for (ImGuiViewport* viewport : ImGui::GetPlatformIO().Viewports)
    {
        if (const platform::IWindow* window = window_of(viewport); window && window->GetId() == id)
            return viewport;
    }
    return nullptr;
}

bool DevToolsService::HandleInput(const DevInputEvent& event)
{
    if (!m_ctx)
        return false;
    ImGui::SetCurrentContext(m_ctx);
    ImGuiIO& io = ImGui::GetIO();

    if (event.type == DevInputEvent::Type::Focus)
    {
        io.AddFocusEvent(event.focused); // every state; never consumed
        return false;
    }
    if (m_state != DevToolsState::Full)
        return false; // Hidden / Light: the game keeps its input

    switch (event.type)
    {
    case DevInputEvent::Type::KeyDown:
    case DevInputEvent::Type::KeyUp:
    {
        const bool down = event.type == DevInputEvent::Type::KeyDown;
        if (event.key >= 0 && static_cast<std::size_t>(event.key) < key_count)
            m_keys_down.set(static_cast<std::size_t>(event.key), down);
        // Releasing one Ctrl keeps ImGuiMod_Ctrl while the other Ctrl is still held.
        if (const ImGuiKey mod = imgui::XrKeyToImGuiMod(event.key); mod != ImGuiKey_None)
            io.AddKeyEvent(mod, down || IsModifierHeld(mod));
        if (const ImGuiKey key = imgui::XrKeyToImGuiKey(event.key); key != ImGuiKey_None)
            io.AddKeyEvent(key, down);
        return true;
    }
    case DevInputEvent::Type::MouseDown:
    case DevInputEvent::Type::MouseUp:
    {
        const int button = imgui::XrMouseToImGuiButton(event.key);
        if (button < 0 || button >= ImGuiMouseButton_COUNT)
            return true;
        const bool down = event.type == DevInputEvent::Type::MouseDown;
        if (down)
            m_mouse_buttons |= 1u << button;
        else
            m_mouse_buttons &= ~(1u << button);
        io.AddMouseButtonEvent(button, down);
        return true;
    }
    case DevInputEvent::Type::MouseMove:
        io.AddMousePosEvent(event.x, event.y);
        return true;
    case DevInputEvent::Type::MouseWheel:
        io.AddMouseWheelEvent(event.x, event.y);
        return true;
    case DevInputEvent::Type::Text:
        if (event.text && io.WantTextInput)
            io.AddInputCharactersUTF8(event.text);
        return true;

    // Window events, not game input: never consumed.
    case DevInputEvent::Type::MouseEnter:
        if (FindViewportByWindowId(event.window_id))
        {
            m_mouse_window_id = event.window_id;
            m_mouse_last_leave_frame = 0;
        }
        return false;
    case DevInputEvent::Type::MouseLeave:
        if (FindViewportByWindowId(event.window_id))
            m_mouse_last_leave_frame = ImGui::GetFrameCount() + 1;
        return false;
    case DevInputEvent::Type::Focus:
        break;
    }
    return false;
}

void DevToolsService::OnAppActivate(bool active)
{
    if (!m_ctx)
        return;
    ImGui::SetCurrentContext(m_ctx);
    ImGui::GetIO().AddFocusEvent(active);
}

void DevToolsService::UpdateMouseData()
{
    ImGuiIO& io = ImGui::GetIO();

    // The mouse left every devtools window with no button held: ImGui no longer owns it.
    if (m_mouse_last_leave_frame && m_mouse_last_leave_frame >= ImGui::GetFrameCount() && m_mouse_buttons == 0)
    {
        m_mouse_window_id = 0;
        m_mouse_last_leave_frame = 0;
        io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    }

    // Keep mouse events while dragging across OS windows (multi-viewport only).
    if (m_viewports)
        SetMouseCapture(m_mouse_buttons != 0);

    platform::IInput* input = m_host->GetInput();
    platform::IWindow* main_window = m_host->GetMainWindow();
    if (io.WantSetMousePos && input && main_window && main_window->HasInputFocus())
    {
        float x = io.MousePos.x;
        float y = io.MousePos.y;
        if (io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable)
        {
            int wx = 0, wy = 0; // desktop -> main window coordinates
            main_window->GetPosition(wx, wy);
            x -= static_cast<float>(wx);
            y -= static_cast<float>(wy);
        }
        input->WarpMouse(*main_window, x, y);
    }
}

void DevToolsService::UpdateMouseCursor()
{
    const ImGuiIO& io = ImGui::GetIO();
    platform::IInput* input = m_host->GetInput();
    if (!input || (io.ConfigFlags & ImGuiConfigFlags_NoMouseCursorChange))
        return;

    platform::SystemCursor cursor = platform::SystemCursor::Arrow;
    // ImGui draws the cursor itself or wants none: hide the OS one.
    if (io.MouseDrawCursor || !imgui::ImGuiCursorToSystemCursor(ImGui::GetMouseCursor(), cursor))
    {
        input->ShowCursor(false);
        return;
    }
    if (input->GetSystemCursor() != cursor)
        input->SetSystemCursor(cursor);
    input->ShowCursor(true);
}

void DevToolsService::UpdateTextInput(bool force_disable)
{
    const bool want = !force_disable && m_ctx && ImGui::GetIO().WantTextInput;
    if (want == m_text_input)
        return;
    m_text_input = want;
    platform::IInput* input = m_host ? m_host->GetInput() : nullptr;
    platform::IWindow* main_window = m_host ? m_host->GetMainWindow() : nullptr;
    if (!input || !main_window)
        return;
    if (want)
        input->StartTextInput(*main_window);
    else
        input->StopTextInput(*main_window);
}

void DevToolsService::SetMouseCapture(bool capture)
{
    if (capture == m_mouse_captured)
        return;
    m_mouse_captured = capture;
    if (platform::IInput* input = m_host ? m_host->GetInput() : nullptr)
        input->CaptureMouse(capture);
}

void DevToolsService::ReleaseInput()
{
    UpdateTextInput(true);
    SetMouseCapture(false);
    if (platform::IInput* input = m_host ? m_host->GetInput() : nullptr)
    {
        input->SetMouseFocusClickthrough(false);
        // UpdateMouseCursor only runs in Full: drop a text / resize shape ImGui left behind.
        if (input->GetSystemCursor() != platform::SystemCursor::Arrow)
            input->SetSystemCursor(platform::SystemCursor::Arrow);
    }
    m_keys_down.reset();
    m_mouse_buttons = 0;
    m_mouse_last_leave_frame = 0;
    if (m_ctx)
    {
        ImGui::SetCurrentContext(m_ctx);
        ImGuiIO& io = ImGui::GetIO();
        io.ClearInputKeys(); // no key / button stays stuck down after the switch
        io.ClearInputMouse();
    }
}

void DevToolsService::RegisterTool(DevTool& tool)
{
    if (tool.owner() == this)
        return;
    if (IDevTools* other = tool.owner())
        other->UnregisterTool(tool); // moves the tool here
    m_tools.push_back(&tool);
    detail::DevToolAccess::SetOwner(tool, this);
    m_tools_dirty = true; // sorted lazily: the tool may still be under construction
}

void DevToolsService::UnregisterTool(DevTool& tool)
{
    const auto it = std::find(m_tools.begin(), m_tools.end(), &tool);
    if (it != m_tools.end())
        m_tools.erase(it);
    if (tool.owner() == this)
        detail::DevToolAccess::SetOwner(tool, nullptr);
}

DevTool* DevToolsService::FindTool(const char* name) const
{
    if (!name)
        return nullptr;
    const auto it = std::find_if(m_tools.begin(), m_tools.end(),
                                 [name](const DevTool* tool) { return std::strcmp(tool->tool_name(), name) == 0; });
    return it != m_tools.end() ? *it : nullptr;
}

bool DevToolsService::IsAnyToolOpen() const
{
    return std::any_of(m_tools.begin(), m_tools.end(), [](const DevTool* tool) { return tool->is_open(); });
}

int DevToolsService::GetDefaultWindowFlags() const
{
    if (m_state == DevToolsState::Full)
        return ImGuiWindowFlags_None;
    // Light (and Hidden): see-through overlays that never take the game's input.
    return ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoMove |
           ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground;
}

void DevToolsService::SortToolsIfNeeded()
{
    if (!m_tools_dirty)
        return;
    std::sort(m_tools.begin(), m_tools.end(), [](const DevTool* left, const DevTool* right)
              { return std::strcmp(left->tool_name(), right->tool_name()) < 0; });
    m_tools_dirty = false;
}

void DevToolsService::DrawMainMenu()
{
    if (!ImGui::BeginMainMenuBar())
        return;

    if (ImGui::BeginMenu("File"))
    {
        m_host->DrawFileMenuItems();
        if (imgui::MenuItemWithShortcut("Hide", nullptr, "Hide the menu bar, keep open tools visible (light mode)."))
            SetState(DevToolsState::Light);
        if (imgui::MenuItemWithShortcut("Close", nullptr, "Close the dev tools and all their windows."))
            SetState(DevToolsState::Hidden);
        ImGui::EndMenu();
    }
#ifndef MASTER_GOLD
    if (ImGui::BeginMenu("Tools"))
    {
        SortToolsIfNeeded();
        for (DevTool* tool : m_tools)
            ImGui::MenuItem(tool->tool_name(), nullptr, &tool->get_open_state());
        ImGui::EndMenu();
    }
#endif
    if (ImGui::BeginMenu("Debug"))
    {
        ImGui::MenuItem("Trace log", nullptr, &m_show_trace);
#ifndef MASTER_GOLD
#ifdef DEBUG
        ImGui::MenuItem("ImGui demo", nullptr, &m_show_demo);
#endif
        ImGui::MenuItem("ImGui metrics", nullptr, &m_show_metrics);
#endif
        ImGui::EndMenu();
    }

    // Fork version in the right corner (#183).
    const float text_width = ImGui::CalcTextSize(m_build_version.c_str()).x;
    const float right = ImGui::GetWindowWidth() - text_width - ImGui::GetStyle().ItemSpacing.x * 2.0f;
    if (right > ImGui::GetCursorPosX())
        ImGui::SameLine(right);
    ImGui::TextDisabled("%s", m_build_version.c_str());

    ImGui::EndMainMenuBar();
}

void DevToolsService::DrawTraceLog()
{
    ImGui::SetNextWindowSize(ImVec2(640.0f, 320.0f), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Trace Log", &m_show_trace, GetDefaultWindowFlags()))
    {
        ImGui::End();
        return;
    }
    const std::uint64_t total = m_trace.Snapshot(m_trace_scratch);
    ImGui::Text("%" PRIu64 " lines total, last %zu kept", total, m_trace_scratch.size());
    ImGui::SameLine();
    if (ImGui::SmallButton("Clear"))
        m_trace.Clear();
    ImGui::Separator();

    ImGui::BeginChild("##trace_lines", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(m_trace_scratch.size()));
    while (clipper.Step())
    {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row)
        {
            const TraceEntry& e = m_trace_scratch[static_cast<std::size_t>(row)];
            ImGui::Text("%6" PRIu64 " [%s] %s", e.sequence, e.category, e.text);
        }
    }
    if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY())
        ImGui::SetScrollHereY(1.0f); // follow the tail unless the user scrolled up
    ImGui::EndChild();
    ImGui::End();
}
} // namespace

std::unique_ptr<IDevTools> CreateDevTools()
{
    return std::make_unique<DevToolsService>();
}
} // namespace xray::devtools
