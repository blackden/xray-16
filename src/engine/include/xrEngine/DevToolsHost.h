#pragma once

// L3 `engine` (M3.6 #38): the engine side of the L2 `devtools` service. Replaces the legacy
// `xray::editor::ide` (`editor_base.*`, `editor_base_input.cpp`) and `Device_imgui.cpp`:
//   - owns the `devtools::IDevTools` service and implements `devtools::IDevToolsHost` over L1
//     `platform` (main window, input, clipboard, displays);
//   - routes engine input (`IInputReceiver`, the console, `kEDITOR` / `kCONSOLE` / `kSCORES` /
//     `kQUIT` bindings) into the service;
//   - drives the frame (`pureFrame` -> DrawTools) and the renderer's ImGui backend (`IImGuiRender`);
//   - bridges the renderer (`render::IRenderBackend` debug surface) and the environment
//     (`CEnvironment` / `CEffect_Rain`) to `IRendererDebugHost` / `IWeatherDebugSource` and owns
//     the "Renderer Playground" and "Weather Gate" panels.
// `CRenderDevice` holds one (`Device.editor()`); `EngineContext::devtools` points at its service.

#include "IInputReceiver.h"
#include "pure.h"

#include "devtools/DevPanels.hpp"
#include "devtools/IDevTools.hpp"

#include <memory>

class IImGuiRender;
struct ImGuiContext;
union SDL_Event;

namespace xray::engine
{
class DevToolsHost final : public devtools::IDevToolsHost,
                           public pureFrame,
                           public pureAppActivate,
                           public pureAppDeactivate,
                           public IInputReceiver
{
public:
    DevToolsHost();
    ~DevToolsHost() override;
    DevToolsHost(const DevToolsHost&) = delete;
    DevToolsHost& operator=(const DevToolsHost&) = delete;

    // Lifecycle. Initialize: after the main window exists (CApplication, after
    // CRenderDevice::Initialize); creates the ImGui context. Shutdown: before the window dies.
    void Initialize();
    void Shutdown();
    [[nodiscard]] bool IsInitialized() const;

    // Renderer ImGui backend (CRenderDevice::Create / Destroy / Reset).
    void OnDeviceCreate();
    void OnDeviceDestroy();
    void OnDeviceResetBegin();
    void OnDeviceResetEnd();

    // Frame (CRenderDevice::FrameMove / DoRender). `logical_*` = window points, `framebuffer_scale`
    // = render pixels per point.
    void BeginFrame(float delta_time, int logical_width, int logical_height, float framebuffer_scale);
    void EndFrame();
    void RenderDrawData(bool render_main); // main window (when rendering), then secondary viewports

    // OS events (CRenderDevice::ProcessEvent): mouse enter / leave, viewport move / resize / close.
    void ProcessEvent(const SDL_Event& event);

    [[nodiscard]] devtools::IDevTools& Service() const { return *m_devtools; }
    [[nodiscard]] ImGuiContext* GetImGuiContext() const;

    // Engine / game API (was `xray::editor::ide`).
    [[nodiscard]] devtools::DevToolsState GetState() const;
    void SetState(devtools::DevToolsState state);
    void SwitchToNextState();
    [[nodiscard]] bool IsActiveState() const; // Full: dev tools own keyboard and mouse
    [[nodiscard]] bool is_shown() const;      // any tool window open
    // Console path (dev tools not Full): follow ImGui's WantTextInput with the OS text input.
    void UpdateTextInput(bool force_disable = false);
    // Explicit registration (legacy `ide_tool` registered itself from its constructor).
    void RegisterTool(devtools::DevTool& tool);
    void UnregisterTool(devtools::DevTool& tool);
    // Tool window flags with the legacy menu bar in the Full state (`ImGuiWindowFlags`).
    [[nodiscard]] int GetToolWindowFlags() const;
    // L4 A-Life data (game simulator); nullptr removes the "A-Life Inspector" panel. Not owned:
    // the source must outlive the registration.
    void SetALifeSource(devtools::IALifeDebugDataSource* source);

    // devtools::IDevToolsHost
    platform::IWindow* GetMainWindow() override;
    platform::IInput* GetInput() override;
    bool SetClipboardText(const char* utf8) override;
    bool GetClipboardText(std::string& out) override;
    bool SupportsViewports() const override;
    std::vector<platform::DisplayInfo> GetDisplays() const override;
    std::unique_ptr<platform::IWindow> CreateViewportWindow(const platform::WindowDesc& desc) override;
    void OnDevToolsStateChanged(devtools::DevToolsState state) override;
    void DrawFileMenuItems() override;

    // pureFrame / pureAppActivate / pureAppDeactivate
    void OnFrame() override;
    void OnAppActivate() override;
    void OnAppDeactivate() override;

    // IInputReceiver (captured while Full; the console forwards its keyboard here too)
    void IR_OnActivate() override;
    void IR_OnDeactivate() override;

    void IR_OnMousePress(int key) override;
    void IR_OnMouseRelease(int key) override;
    void IR_OnMouseWheel(float x, float y) override;
    void IR_OnMouseMove(int x, int y) override;

    void IR_OnKeyboardPress(int key) override;
    void IR_OnKeyboardRelease(int key) override;
    void IR_OnTextInput(pcstr text) override;

    void IR_OnControllerPress(int key, const ControllerAxisState& state) override;
    void IR_OnControllerRelease(int key, const ControllerAxisState& state) override;

private:
    class RendererBridge;
    class WeatherBridge;

    bool Feed(const devtools::DevInputEvent& event);
    void FeedKey(int key, bool down);
    void SyncGLErrorCapture(devtools::DevToolsState state);

    std::unique_ptr<devtools::IDevTools> m_devtools;
    std::unique_ptr<RendererBridge> m_renderer;
    std::unique_ptr<WeatherBridge> m_weather;
    std::unique_ptr<devtools::RendererPlayground> m_renderer_panel;
    std::unique_ptr<devtools::WeatherGatePanel> m_weather_panel;
    std::unique_ptr<devtools::ALifeInspector> m_alife_panel;
    IImGuiRender* m_imgui_render = nullptr; // IRenderFactory::CreateImGuiRender / DestroyImGuiRender or NullImGuiRender
    bool m_owns_null_imgui_render{};
    bool m_console_text_input = false;
};
} // namespace xray::engine
