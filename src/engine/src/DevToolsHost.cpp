// L3 `engine` (M3.6 #38): engine host of the L2 `devtools` service (see DevToolsHost.h).
// Replaces `Device_imgui.cpp`, `editor_base.cpp` and `editor_base_input.cpp`.

#include "stdafx.h"

#include "DevToolsHost.h"

#include "Environment.h"
#include "IGame_Persistent.h"
#include "XR_IOConsole.h"
#include "xr_input.h"

#include "Include/xrRender/ImGuiRender.h"
#include "Include/xrRender/RenderFactory.h"
#include "devtools/ImGuiHelpers.hpp"
#include "platform/IPlatform.hpp"
#include "render/IRenderFrontend.hpp"

#include <imgui_internal.h>

#include <SDL3/SDL.h>

#include <cstring>

namespace xray::engine
{
namespace
{
render::IRenderBackend* ActiveRenderBackend()
{
    render::IRenderFrontend* frontend = xray::engine::GetEngine().GetContext().render_frontend;
    return frontend ? frontend->GetBackend() : nullptr;
}

bool AnyImGuiWindowFocused(ImGuiContext* ctx)
{
    if (!ctx)
        return false;
    ImGui::SetCurrentContext(ctx);
    return ImGui::IsWindowFocused(ImGuiFocusedFlags_AnyWindow);
}

// SDL3 scancodes LCTRL (224) .. RGUI (231): the keys that carry an ImGui modifier.
constexpr int first_modifier_key = SDL_SCANCODE_LCTRL;
constexpr int last_modifier_key = SDL_SCANCODE_RGUI;

// Headless ImGui renderer backend (`renderer_null`, M3.8 #40): tells ImGui 1.92 that
// textures are supported so `ImGui::NewFrame()` builds the font atlas cleanly without GPU ops.
class NullImGuiRender final : public IImGuiRender
{
public:
    void Copy(IImGuiRender&) override {}
    void Frame() override {}
    void Render(ImDrawData*) override {}

    void OnDeviceCreate(ImGuiContext* context) override
    {
        ImGui::SetCurrentContext(context);
        ImGuiIO& io = ImGui::GetIO();
        io.BackendRendererName = "imgui_impl_null";
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    }

    void OnDeviceDestroy() override
    {
        if (ImGui::GetCurrentContext())
        {
            ImGuiIO& io = ImGui::GetIO();
            io.BackendRendererName = nullptr;
            io.BackendFlags &= ~ImGuiBackendFlags_RendererHasTextures;
        }
    }

    void OnDeviceResetBegin() override {}
    void OnDeviceResetEnd() override {}
};
} // namespace

// --- renderer bridge ---------------------------------------------------------------------------

// `devtools::IRendererDebugHost` over the selected renderer's `render::IRenderBackend` debug
// surface and the device frame statistics. The two layers keep their own plain types (no L2->L2
// include): GL errors and pipeline toggles are copied across here.
class DevToolsHost::RendererBridge final : public devtools::IRendererDebugHost
{
public:
    const char* GetRendererName() const override
    {
        const render::IRenderBackend* backend = ActiveRenderBackend();
        return backend ? backend->GetName() : "none";
    }

    devtools::RendererFrameStats GetFrameStats() const override
    {
        devtools::RendererFrameStats stats;
        const auto& device = xray::engine::GetDevice().GetStats();
        stats.fps = device.fFPS;
        stats.render_fps = device.fRFPS;
        stats.tps = device.fTPS;
        if (const render::IRenderBackend* backend = ActiveRenderBackend())
        {
            const render::RenderDebugSnapshot snapshot = backend->GetDebugSnapshot();
            stats.draw_calls = snapshot.draw_calls;
            stats.vertices = snapshot.vertices;
            stats.polygons = snapshot.polygons;
        }
        return stats;
    }

    devtools::RendererGLState GetGLState() const override
    {
        devtools::RendererGLState state;
        if (const render::IRenderBackend* backend = ActiveRenderBackend())
        {
            const render::RenderDebugSnapshot snapshot = backend->GetDebugSnapshot();
            state.vao = snapshot.vao;
            state.program = snapshot.program;
            state.draw_fbo = snapshot.draw_fbo;
            state.read_fbo = snapshot.read_fbo;
        }
        return state;
    }

    devtools::GLErrorRing* GetGLErrorRing() override
    {
        render::IRenderBackend* backend = ActiveRenderBackend();
        render::GLErrorRing* source = backend ? backend->GetGLErrorRing() : nullptr;
        if (!source)
            return nullptr;
        // Pull what the backend captured since the last call; the panel's "Clear" only clears
        // this copy (the backend ring is append-only).
        m_error_cursor = source->CopySince(m_error_cursor, m_error_scratch);
        for (const render::GLErrorRecord& e : m_error_scratch)
            m_errors.Push(e.error, e.expr, e.file, e.line, e.frame);
        return &m_errors;
    }

    void EnumerateRenderTargets(std::vector<devtools::RenderTargetInfo>& out) const override
    {
        out.clear();
        const render::IRenderBackend* backend = ActiveRenderBackend();
        if (!backend)
            return;
        backend->EnumerateDebugRenderTargets(m_target_scratch);
        out.reserve(m_target_scratch.size());
        for (const render::RenderTargetDebugInfo& rt : m_target_scratch)
        {
            devtools::RenderTargetInfo info;
            info.name = rt.name;
            info.width = rt.width;
            info.height = rt.height;
            info.color_texture = rt.color_texture;
            info.depth_texture = rt.depth_texture;
            info.has_color = rt.has_color;
            info.has_depth = rt.has_depth;
            out.push_back(std::move(info));
        }
    }

    devtools::RendererDebugToggles* GetDebugToggles() override
    {
        render::RenderDebugToggles* target = BackendToggles();
        if (!target)
        {
            m_toggles_bound = false;
            return nullptr;
        }
        if (m_toggles_bound)
            PushToggles(*target); // the panel edited the copy it got last time
        else
            PullToggles(*target);
        m_toggles_bound = true;
        return &m_toggles;
    }

    // Applies the panel's last edits even when it stops asking (tab closed). Once per frame.
    void FlushToggles()
    {
        if (!m_toggles_bound)
            return;
        if (render::RenderDebugToggles* target = BackendToggles())
            PushToggles(*target);
        else
            m_toggles_bound = false;
    }

    bool SupportsShaderHotReload() const override
    {
        const render::IRenderBackend* backend = ActiveRenderBackend();
        return backend && backend->SupportsShaderHotReload();
    }
    // No shader file watcher in this build: the change list stays empty.
    void GetShaderChanges(std::vector<devtools::ShaderChangeEntry>& out) const override { out.clear(); }
    void ClearShaderChanges() override {}
    bool RequestShaderReload() override
    {
        render::IRenderBackend* backend = ActiveRenderBackend();
        return backend && backend->RequestShaderReload();
    }
    std::string GetShaderCachePath() const override
    {
        string_path path;
        FS.update_path(path, "$app_data_root$", "shaders_cache_oxr");
        convert_path_separators(path);
        return path;
    }

private:
    static render::RenderDebugToggles* BackendToggles()
    {
        render::IRenderBackend* backend = ActiveRenderBackend();
        return backend ? backend->GetDebugToggles() : nullptr;
    }

    void PullToggles(const render::RenderDebugToggles& from)
    {
        m_toggles.shadows = from.shadows;
        m_toggles.occlusion = from.occlusion;
        m_toggles.details = from.details;
        m_toggles.wallmarks = from.wallmarks;
        m_toggles.lights = from.lights;
    }

    void PushToggles(render::RenderDebugToggles& to) const
    {
        to.shadows = m_toggles.shadows;
        to.occlusion = m_toggles.occlusion;
        to.details = m_toggles.details;
        to.wallmarks = m_toggles.wallmarks;
        to.lights = m_toggles.lights;
    }

    devtools::GLErrorRing m_errors;
    std::uint64_t m_error_cursor = 0;
    std::vector<render::GLErrorRecord> m_error_scratch;
    mutable std::vector<render::RenderTargetDebugInfo> m_target_scratch;
    devtools::RendererDebugToggles m_toggles;
    bool m_toggles_bound = false;
};

// --- weather bridge ----------------------------------------------------------------------------

// `devtools::IWeatherDebugSource` over the current game's environment: the panel outlives levels
// and game persistents, so it looks the environment up on every call.
class DevToolsHost::WeatherBridge final : public devtools::IWeatherDebugSource
{
public:
    bool GetWeatherGateSnapshot(devtools::WeatherGateSnapshot& out) const override
    {
        if (!g_pGamePersistent || !g_pGamePersistent->pEnvironment)
        {
            out = {};
            return false;
        }
        return g_pGamePersistent->Environment().GetWeatherGateSnapshot(out);
    }

    void ResetCounters() override
    {
        if (g_pGamePersistent && g_pGamePersistent->pEnvironment)
            g_pGamePersistent->Environment().ResetWeatherGateCounters();
    }
};

// --- host --------------------------------------------------------------------------------------

DevToolsHost::DevToolsHost()
    : m_devtools(devtools::CreateDevTools()), m_renderer(std::make_unique<RendererBridge>()),
      m_weather(std::make_unique<WeatherBridge>())
{
    m_renderer_panel = std::make_unique<devtools::RendererPlayground>(*m_renderer);
    m_weather_panel = std::make_unique<devtools::WeatherGatePanel>(*m_weather);
    m_devtools->RegisterTool(*m_renderer_panel);
    m_devtools->RegisterTool(*m_weather_panel);
}

DevToolsHost::~DevToolsHost()
{
    Shutdown();
    // Panels unregister themselves; the service clears any owner left on outside tools.
    m_alife_panel.reset();
    m_weather_panel.reset();
    m_renderer_panel.reset();
    m_devtools.reset();
}

void DevToolsHost::Initialize()
{
    if (m_devtools->IsInitialized())
        return;
    ZoneScoped;

    // Before the context exists: ImGui frees with the allocator it allocated with.
    ImGui::SetAllocatorFunctions([](size_t size, void* /*user_data*/) { return xr_malloc(size); },
                                 [](void* ptr, void* /*user_data*/) { xr_free(ptr); });

    devtools::DevToolsDesc desc;
    string_path path;
    FS.update_path(path, "$app_data_root$", "imgui.ini");
    convert_path_separators(path);
    desc.ini_path = path;
    FS.update_path(path, "$logs$", "imgui_log.txt");
    desc.log_path = path;
    desc.viewports = SupportsViewports();
#ifdef DEBUG
    desc.debug_checks = true;
#endif
    if (!m_devtools->Initialize(*this, desc))
        Msg("! devtools: initialization failed");
}

void DevToolsHost::Shutdown()
{
    if (!m_devtools || !m_devtools->IsInitialized())
        return;
    ZoneScoped;
    // The only teardown of the renderer ImGui backend: CRenderDevice::Destroy() does not call it,
    // and ~CApplication runs DestroyDevTools() before device.Destroy(), so the GL context is live.
    OnDeviceDestroy();
    UpdateTextInput(true);
    if (GetState() == devtools::DevToolsState::Full && xray::engine::GetInput())
        IR_Release();
    SyncGLErrorCapture(devtools::DevToolsState::Hidden);
    m_devtools->Shutdown();
}

bool DevToolsHost::IsInitialized() const
{
    return m_devtools && m_devtools->IsInitialized();
}

ImGuiContext* DevToolsHost::GetImGuiContext() const
{
    return m_devtools ? m_devtools->GetImGuiContext() : nullptr;
}

void DevToolsHost::OnDeviceCreate()
{
    ImGuiContext* ctx = GetImGuiContext();
    if (!ctx || m_imgui_render)
        return;
    const render::IRenderBackend* backend = ActiveRenderBackend();
    const bool use_null_imgui =
        !xray::engine::Runtime().render_factory || (backend && backend->GetKind() == render::RenderBackendKind::Null);
    if (!use_null_imgui)
    {
        m_imgui_render = xray::engine::Runtime().render_factory->CreateImGuiRender();
        m_owns_null_imgui_render = false;
    }
    else
    {
        m_imgui_render = xr_new<NullImGuiRender>();
        m_owns_null_imgui_render = true;
    }
    if (m_imgui_render)
        m_imgui_render->OnDeviceCreate(ctx);
}

void DevToolsHost::OnDeviceDestroy()
{
    if (!m_imgui_render)
        return;
    if (ImGuiContext* ctx = GetImGuiContext())
        ImGui::SetCurrentContext(ctx);
    m_imgui_render->OnDeviceDestroy();
    if (m_owns_null_imgui_render)
    {
        xr_delete(m_imgui_render);
        m_owns_null_imgui_render = false;
    }
    else if (xray::engine::Runtime().render_factory)
    {
        xray::engine::Runtime().render_factory->DestroyImGuiRender(m_imgui_render);
    }
    m_imgui_render = nullptr;
}

void DevToolsHost::OnDeviceResetBegin()
{
    if (!m_imgui_render)
        return;
    ImGuiContext* ctx = GetImGuiContext();
    if (!ctx)
        return;
    ImGui::SetCurrentContext(ctx);
    m_imgui_render->OnDeviceResetBegin();
}

void DevToolsHost::OnDeviceResetEnd()
{
    if (!m_imgui_render)
        return;
    ImGuiContext* ctx = GetImGuiContext();
    if (!ctx)
        return;
    ImGui::SetCurrentContext(ctx);
    m_imgui_render->OnDeviceResetEnd();
}

void DevToolsHost::BeginFrame(float delta_time, int logical_width, int logical_height, float framebuffer_scale)
{
    ImGuiContext* ctx = GetImGuiContext();
    if (!ctx)
        return;
    ImGui::SetCurrentContext(ctx);
    if (m_imgui_render)
        m_imgui_render->Frame();

    devtools::DevFrameInfo frame;
    frame.delta_time = delta_time;
    frame.display_width = logical_width;
    frame.display_height = logical_height;
    frame.framebuffer_scale = framebuffer_scale;
    m_devtools->BeginFrame(frame);
}

void DevToolsHost::EndFrame()
{
    m_devtools->EndFrame();
}

void DevToolsHost::RenderDrawData(bool render_main)
{
    ImGuiContext* ctx = GetImGuiContext();
    if (!ctx)
        return;
    ImGui::SetCurrentContext(ctx);
    if (render_main && m_imgui_render)
    {
        if (ImDrawData* data = ImGui::GetDrawData())
            m_imgui_render->Render(data);
    }

    const ImGuiIO& io = ImGui::GetIO();
    if (!m_owns_null_imgui_render && (io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable) &&
        (io.BackendFlags & ImGuiBackendFlags_PlatformHasViewports))
    {
        // Every viewport window makes its own GL context current: restore the renderer's.
        SDL_Window* window = SDL_GL_GetCurrentWindow();
        SDL_GLContext context = SDL_GL_GetCurrentContext();
        ImGui::RenderPlatformWindowsDefault();
        SDL_GL_MakeCurrent(window, context);
    }
}

void DevToolsHost::ProcessEvent(const SDL_Event& event)
{
    ImGuiContext* ctx = GetImGuiContext();
    if (!ctx)
        return;

    switch (event.type)
    {
    case SDL_EVENT_WINDOW_MOUSE_ENTER:
    case SDL_EVENT_WINDOW_MOUSE_LEAVE:
    {
        devtools::DevInputEvent e;
        e.type = event.type == SDL_EVENT_WINDOW_MOUSE_ENTER ? devtools::DevInputEvent::Type::MouseEnter
                                                            : devtools::DevInputEvent::Type::MouseLeave;
        e.window_id = event.window.windowID;
        Feed(e);
        break;
    }

    case SDL_EVENT_WINDOW_MOVED:
    case SDL_EVENT_WINDOW_RESIZED:
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
    {
        // Secondary viewport windows (the main one is handled by CRenderDevice). Their
        // PlatformHandle is the `platform::IWindow` the service created through this host.
        ImGui::SetCurrentContext(ctx);
        for (ImGuiViewport* viewport : ImGui::GetPlatformIO().Viewports)
        {
            const auto* window = static_cast<const platform::IWindow*>(viewport->PlatformHandle);
            if (!window || window == xray::engine::GetDevice().GetWindow() || window->GetId() != event.window.windowID)
                continue;
            if (event.type == SDL_EVENT_WINDOW_MOVED)
                viewport->PlatformRequestMove = true;
            else if (event.type == SDL_EVENT_WINDOW_RESIZED)
                viewport->PlatformRequestResize = true;
            else
                viewport->PlatformRequestClose = true;
            break;
        }
        break;
    }

    default:
        break;
    } // switch (event.type)
}

devtools::DevToolsState DevToolsHost::GetState() const
{
    return m_devtools->GetState();
}

void DevToolsHost::SetState(devtools::DevToolsState state)
{
    m_devtools->SetState(state);
}

void DevToolsHost::SwitchToNextState()
{
    m_devtools->SwitchToNextState();
}

bool DevToolsHost::IsActiveState() const
{
    return GetState() == devtools::DevToolsState::Full;
}

bool DevToolsHost::is_shown() const
{
    return m_devtools->IsAnyToolOpen();
}

void DevToolsHost::UpdateTextInput(bool force_disable /*= false*/)
{
    ImGuiContext* ctx = GetImGuiContext();
    const bool want = !force_disable && ctx && ImGui::GetIO(ctx).WantTextInput;
    if (want == m_console_text_input)
        return;
    m_console_text_input = want;
    if (!xray::engine::GetInput())
        return;
    if (want)
        xray::engine::GetInput()->EnableTextInput();
    else
        xray::engine::GetInput()->DisableTextInput();
}

void DevToolsHost::RegisterTool(devtools::DevTool& tool)
{
    m_devtools->RegisterTool(tool);
}

void DevToolsHost::UnregisterTool(devtools::DevTool& tool)
{
    m_devtools->UnregisterTool(tool);
}

int DevToolsHost::GetToolWindowFlags() const
{
    const int flags = m_devtools->GetDefaultWindowFlags();
    return IsActiveState() ? flags | ImGuiWindowFlags_MenuBar : flags;
}

void DevToolsHost::SetALifeSource(devtools::IALifeDebugDataSource* source)
{
    m_alife_panel.reset(); // unregisters the previous panel
    if (!source)
        return;
    m_alife_panel = std::make_unique<devtools::ALifeInspector>(*source);
    m_devtools->RegisterTool(*m_alife_panel);
}

// --- devtools::IDevToolsHost -------------------------------------------------------------------

platform::IWindow* DevToolsHost::GetMainWindow()
{
    return xray::engine::GetDevice().GetWindow();
}

platform::IInput* DevToolsHost::GetInput()
{
    platform::IPlatform* platform = xray::engine::GetDevice().GetPlatform();
    return platform ? &platform->GetInput() : nullptr;
}

bool DevToolsHost::SetClipboardText(const char* utf8)
{
    platform::IPlatform* platform = xray::engine::GetDevice().GetPlatform();
    return platform && platform->SetClipboardText(utf8);
}

bool DevToolsHost::GetClipboardText(std::string& out)
{
    const platform::IPlatform* platform = xray::engine::GetDevice().GetPlatform();
    return platform && platform->GetClipboardText(out);
}

bool DevToolsHost::SupportsViewports() const
{
#if defined(IMGUI_ENABLE_VIEWPORTS) && SDL_HAS_CAPTURE_AND_GLOBAL_MOUSE
    // Backends with a global mouse position only ("wayland" and "rpi" have none): a white-list.
    const char* driver = SDL_GetCurrentVideoDriver();
    if (!driver)
        return false;
    for (const char* name : {"windows", "cocoa", "x11", "DIVE", "VMAN"})
    {
        if (std::strncmp(driver, name, std::strlen(name)) == 0)
            return true;
    }
#endif
    // Secondary OS windows stay off until the build enables IMGUI_ENABLE_VIEWPORTS (as before).
    return false;
}

std::vector<platform::DisplayInfo> DevToolsHost::GetDisplays() const
{
    const platform::IPlatform* platform = xray::engine::GetDevice().GetPlatform();
    return platform ? platform->GetDisplays() : std::vector<platform::DisplayInfo>{};
}

std::unique_ptr<platform::IWindow> DevToolsHost::CreateViewportWindow(const platform::WindowDesc& desc)
{
    platform::IPlatform* platform = xray::engine::GetDevice().GetPlatform();
    if (!platform)
        return nullptr;
    std::unique_ptr<platform::IWindow> window = platform->CreateWindow(desc);
    if (!window || !desc.opengl)
        return window;

    // Own GL context sharing the renderer's objects (font atlas, ImGui shaders); creating it
    // makes it current, so the renderer's context is restored right after.
    SDL_Window* current_window = SDL_GL_GetCurrentWindow();
    SDL_GLContext current_context = SDL_GL_GetCurrentContext();
    SDL_GL_SetAttribute(SDL_GL_SHARE_WITH_CURRENT_CONTEXT, 1);
    const bool created = window->CreateGLContext(platform::GLContextDesc{});
    SDL_GL_SetAttribute(SDL_GL_SHARE_WITH_CURRENT_CONTEXT, 0);
    SDL_GL_MakeCurrent(current_window, current_context);
    if (!created)
        Msg("! devtools: no GL context for a viewport window: %s", SDL_GetError());
    return window;
}

void DevToolsHost::OnDevToolsStateChanged(devtools::DevToolsState state)
{
    if (xray::engine::GetInput())
    {
        // Full owns keyboard and mouse (IR_OnActivate releases the game grab); Hidden / Light
        // give them back to the game.
        if (state == devtools::DevToolsState::Full)
            IR_Capture();
        else
            IR_Release();
    }
    SyncGLErrorCapture(state);
}

void DevToolsHost::DrawFileMenuItems()
{
    if (imgui::MenuItemWithShortcut("Console", GetActionBinding(kCONSOLE),
                                    "Show engine console.\n"
                                    "Key shortcut will only work when no window is in focus",
                                    xray::engine::GetConsole() && xray::engine::GetConsole()->bVisible))
    {
        if (xray::engine::GetConsole())
        {
            if (xray::engine::GetConsole()->bVisible)
                xray::engine::GetConsole()->Hide();
            else
                xray::engine::GetConsole()->Show();
        }
    }

    if (imgui::MenuItemWithShortcut("Stats", GetActionBinding(kSCORES),
                                    "Show engine statistics.\n"
                                    "Key shortcut will only work when no window is in focus",
                                    psDeviceFlags.test(rsStatistic)))
    {
        psDeviceFlags.set(rsStatistic, !psDeviceFlags.test(rsStatistic));
    }
}

void DevToolsHost::SyncGLErrorCapture(devtools::DevToolsState state)
{
    if (render::IRenderBackend* backend = ActiveRenderBackend())
    {
        if (render::GLErrorRing* ring = backend->GetGLErrorRing())
            ring->SetCaptureEnabled(state != devtools::DevToolsState::Hidden);
    }
}

// --- pureFrame / pureAppActivate / pureAppDeactivate ------------------------------------------

void DevToolsHost::OnFrame()
{
    ZoneScoped;
    m_devtools->DrawTools();
    m_renderer->FlushToggles();
}

void DevToolsHost::OnAppActivate()
{
    m_devtools->OnAppActivate(true);
}

void DevToolsHost::OnAppDeactivate()
{
    m_devtools->OnAppActivate(false);
}

// --- IInputReceiver ----------------------------------------------------------------------------

bool DevToolsHost::Feed(const devtools::DevInputEvent& event)
{
    return m_devtools->HandleInput(event);
}

void DevToolsHost::FeedKey(int key, bool down)
{
    if (IsActiveState())
    {
        devtools::DevInputEvent e;
        e.type = down ? devtools::DevInputEvent::Type::KeyDown : devtools::DevInputEvent::Type::KeyUp;
        e.key = key;
        Feed(e);
        return;
    }

    // The console forwards its keyboard while the dev tools are Hidden / Light; the service
    // takes input only in Full, so feed ImGui directly (as the legacy editor did).
    ImGuiContext* ctx = GetImGuiContext();
    if (!ctx)
        return;
    ImGui::SetCurrentContext(ctx);
    ImGuiIO& io = ImGui::GetIO();
    if (const ImGuiKey mod = imgui::XrKeyToImGuiMod(key); mod != ImGuiKey_None)
    {
        bool held = down;
        for (int other = first_modifier_key; !held && other <= last_modifier_key; ++other)
            held = other != key && imgui::XrKeyToImGuiMod(other) == mod && IR_GetKeyState(other);
        io.AddKeyEvent(mod, held);
    }
    if (const ImGuiKey imkey = imgui::XrKeyToImGuiKey(key); imkey != ImGuiKey_None)
        io.AddKeyEvent(imkey, down);
}

void DevToolsHost::IR_OnActivate()
{
    if (xray::engine::GetInput())
        xray::engine::GetInput()->GrabInput(false);
}

void DevToolsHost::IR_OnDeactivate()
{
    UpdateTextInput(true);
    if (xray::engine::GetInput())
        xray::engine::GetInput()->GrabInput(true);
}

void DevToolsHost::IR_OnMousePress(int key)
{
    devtools::DevInputEvent e;
    e.type = devtools::DevInputEvent::Type::MouseDown;
    e.key = key;
    Feed(e);
}

void DevToolsHost::IR_OnMouseRelease(int key)
{
    devtools::DevInputEvent e;
    e.type = devtools::DevInputEvent::Type::MouseUp;
    e.key = key;
    Feed(e);
}

void DevToolsHost::IR_OnMouseWheel(float x, float y)
{
    devtools::DevInputEvent e;
    e.type = devtools::DevInputEvent::Type::MouseWheel;
    e.x = x;
    e.y = y;
    Feed(e);
}

void DevToolsHost::IR_OnMouseMove(int /*dx*/, int /*dy*/)
{
    // The engine reports relative motion; ImGui wants an absolute position (window, or desktop
    // with viewports).
    ImGuiContext* ctx = GetImGuiContext();
    if (!ctx || !xray::engine::GetInput())
        return;
    const bool global = (ImGui::GetIO(ctx).ConfigFlags & ImGuiConfigFlags_ViewportsEnable) != 0;
    Ivector2 p;
    xray::engine::GetInput()->iGetAsyncMousePos(p, global);

    devtools::DevInputEvent e;
    e.type = devtools::DevInputEvent::Type::MouseMove;
    e.x = static_cast<float>(p.x);
    e.y = static_cast<float>(p.y);
    Feed(e);
}

void DevToolsHost::IR_OnKeyboardPress(int key)
{
    ImGuiContext* ctx = GetImGuiContext();
    switch (GetBindedAction(key))
    {
    case kEDITOR:
        SwitchToNextState();
        return;

    case kCONSOLE:
        if (!AnyImGuiWindowFocused(ctx) && xray::engine::GetConsole())
        {
            if (xray::engine::GetConsole()->bVisible)
                xray::engine::GetConsole()->Hide();
            else
                xray::engine::GetConsole()->Show();
            return;
        }
        break;

    case kSCORES:
        if (!AnyImGuiWindowFocused(ctx))
        {
            psDeviceFlags.set(rsStatistic, !psDeviceFlags.test(rsStatistic));
            return;
        }
        break;

    case kQUIT:
    {
        if (!ctx)
            break;
        ImGui::SetCurrentContext(ctx);
        if (ImGui::GetIO().WantTextInput || ctx->DebugItemPickerActive)
            break; // ImGui uses Escape itself

        // First Escape drops the window focus, the second one hides the dev tools.
        if (ImGui::IsWindowFocused(ImGuiFocusedFlags_AnyWindow))
        {
            ImGui::SetWindowFocus(nullptr);
            return;
        }
        SetState(devtools::DevToolsState::Hidden);
        return;
    }

    default:
        break;
    } // switch (GetBindedAction(key))

    FeedKey(key, true);
}

void DevToolsHost::IR_OnKeyboardRelease(int key)
{
    FeedKey(key, false);
}

void DevToolsHost::IR_OnTextInput(pcstr text)
{
    if (IsActiveState())
    {
        devtools::DevInputEvent e;
        e.type = devtools::DevInputEvent::Type::Text;
        e.text = text;
        Feed(e);
        return;
    }
    // Console path (see FeedKey).
    ImGuiContext* ctx = GetImGuiContext();
    if (!ctx || !text)
        return;
    ImGuiIO& io = ImGui::GetIO(ctx);
    if (io.WantTextInput)
        io.AddInputCharactersUTF8(text);
}

void DevToolsHost::IR_OnControllerPress(int key, const ControllerAxisState& /*state*/)
{
    // Buttons map to ImGui gamepad keys; analog triggers have no DevInputEvent yet.
    if (key > XR_CONTROLLER_BUTTON_INVALID && key < XR_CONTROLLER_BUTTON_MAX)
        FeedKey(key, true);
}

void DevToolsHost::IR_OnControllerRelease(int key, const ControllerAxisState& /*state*/)
{
    if (key > XR_CONTROLLER_BUTTON_INVALID && key < XR_CONTROLLER_BUTTON_MAX)
        FeedKey(key, false);
}
} // namespace xray::engine
