#pragma once

// L2 `devtools` (M3.6 #38): the ImGui developer-tools service. Owns the ImGui context, the
// Hidden / Full / Light state machine, the tool registry (`DevPanels.hpp`) and the ImGui platform
// layer (`ImGuiPlatformIO`: clipboard, IME, multi-viewport windows) on top of `IDevToolsHost`.
// No SDL, no `GEnv` / `Device` / `Engine`: L3 creates it, injects the host and feeds input.
//
// Frame order (L3): BeginFrame -> DrawTools -> EndFrame -> renderer draws ImGui::GetDrawData(), then
// (multi-viewport) ImGui::RenderPlatformWindowsDefault(). Every ImGuiViewport::PlatformHandle is a
// `platform::IWindow*` (main window included), PlatformHandleRaw its native handle: the L3 renderer
// wires `ImGuiPlatformIO::Renderer_*` and makes the window's GL context current through it.

#include "devtools/DbgTrace.hpp"
#include "devtools/IDevToolsHost.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

struct ImGuiContext;

namespace xray::devtools
{
class DevTool;

struct DevToolsDesc
{
    std::string ini_path;      // ImGui layout + tool settings ("[OpenXRay][<tool>]"); empty = none
    std::string log_path;      // ImGui log file; empty = none
    bool viewports = true;     // multi-viewport, only when the host SupportsViewports()
    bool docking = true;       // ImGuiConfigFlags_DockingEnable
    bool debug_checks = false; // ImGui error-recovery asserts + ID conflict highlight (DEBUG builds)
};

struct DevFrameInfo
{
    float delta_time = 1.0f / 60.0f; // seconds; <= 0 is clamped to a tiny positive step
    int display_width = 0;           // main window logical size; 0 = ask the host's main window
    int display_height = 0;
    float framebuffer_scale = 0.0f; // drawable / logical; <= 0 = main window pixel density (or 1)
};

// Input from L3 (engine `IInputReceiver` callbacks, platform window events), engine codes.
struct DevInputEvent
{
    enum class Type : std::uint8_t
    {
        KeyDown,    // key: SDL3 scancode (`platform/InputCodes.hpp`)
        KeyUp,      //
        MouseDown,  // key: MOUSE_1..MOUSE_5
        MouseUp,    //
        MouseMove,  // x, y: absolute (window or, with viewports, desktop) position
        MouseWheel, // x, y: wheel delta
        Text,       // text: UTF-8, valid during the call
        Focus,      // focused: application focus gained / lost
        MouseEnter, // window_id: platform window the mouse entered
        MouseLeave, // window_id: platform window the mouse left
    };

    Type type{};
    int key = 0;
    float x = 0.0f;
    float y = 0.0f;
    const char* text = nullptr;
    bool focused = false;
    std::uint32_t window_id = 0;
};

class IDevTools
{
public:
    virtual ~IDevTools() = default;

    // Creates the ImGui context and platform layer. false when already initialised.
    virtual bool Initialize(IDevToolsHost& host, const DevToolsDesc& desc) = 0;
    // Destroys viewport windows and the context; registered tools stay registered (no context).
    virtual void Shutdown() = 0;
    virtual bool IsInitialized() const = 0;
    virtual ImGuiContext* GetImGuiContext() const = 0;

    virtual void BeginFrame(const DevFrameInfo& frame) = 0; // ImGui::NewFrame + cursor / IME / capture sync
    virtual void DrawTools() = 0;                           // menu bar (Full) + open tools (Full, Light)
    virtual void EndFrame() = 0;                            // ImGui::Render + secondary viewport update
    virtual std::uint64_t GetFrameCount() const = 0;        // completed BeginFrame/EndFrame pairs

    virtual DevToolsState GetState() const = 0;
    virtual void SetState(DevToolsState state) = 0;
    // Hidden -> Full -> Light (when a tool is open, else Hidden) -> Hidden. L3 binds it to `kEDITOR`.
    virtual void SwitchToNextState() = 0;

    // true = consumed: the game must not see the event. Only Full consumes input.
    virtual bool HandleInput(const DevInputEvent& event) = 0;
    virtual void OnAppActivate(bool active) = 0;

    // Explicit registry (no singleton): a tool belongs to at most one IDevTools and unregisters
    // itself on destruction. Registering a tool owned by another service moves it.
    virtual void RegisterTool(DevTool& tool) = 0;
    virtual void UnregisterTool(DevTool& tool) = 0;
    virtual std::size_t GetToolCount() const = 0;
    virtual DevTool* FindTool(const char* name) const = 0;
    virtual bool IsAnyToolOpen() const = 0;
    // ImGuiWindowFlags for tool windows in the current state (Light: no inputs, no decoration).
    virtual int GetDefaultWindowFlags() const = 0;

    // DBG_TRACE sink installed while initialised ("Trace Log" window in the Debug menu).
    virtual const TraceRing& GetTraceRing() const = 0;
};

std::unique_ptr<IDevTools> CreateDevTools();
} // namespace xray::devtools
