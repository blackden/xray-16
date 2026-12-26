// L2 `devtools` (M3.6 #38): the dev-tools service without the engine, a GPU or SDL.
//  - IDevTools lifecycle: Initialize / double Initialize / Shutdown, trace sink install + restore
//  - Hidden / Full / Light state machine, host notifications, Light window flags
//  - DevInputEvent: only Full consumes input, focus is never consumed, keys / mouse reach ImGui,
//    leaving Full releases held keys, capture and click-through
//  - clipboard through the host, multi-viewport callbacks on mock platform windows
//  - tool registry: register / move / unregister on destruction, ini settings round trip
//  - RendererPlayground + GLErrorRing snapshot, WeatherGatePanel / ALifeInspector on mock sources
//  - BuildInfo: FormatBuildVersion rules, GetBuildVersionString() = XRAY_FORK_VERSION + commit
//  - Archive.hpp pack / read / unpack / diff round trip and the xrCompress / xrUnpack executables

#include "common/temp_dir.hpp"
#include "common/xr_test.hpp"

#include "core/xrCore.h"

#include "devtools/BuildInfo.hpp"
#include "devtools/DbgTrace.hpp"
#include "devtools/DevPanels.hpp"
#include "devtools/IDevTools.hpp"
#include "devtools/tools/Archive.hpp"
#include "platform/InputCodes.hpp"

#include <imgui.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace dt = xray::devtools;
namespace ar = xray::devtools::archive;
namespace platform = xray::platform;

namespace
{
// --- mock platform -----------------------------------------------------------------------------

struct MockWindow final : platform::IWindow
{
    std::uint32_t id;
    int x = 0, y = 0, w = 1280, h = 720;
    float density = 1.0f;
    float opacity = 1.0f;
    bool shown = false, focused = true, minimized = false;
    IWindow* parent = nullptr;
    int swaps = 0, make_current = 0, raises = 0;
    std::string title;
    std::vector<MockWindow*>* registry = nullptr;

    explicit MockWindow(std::uint32_t window_id) : id(window_id) {}
    ~MockWindow() override
    {
        if (registry)
            registry->erase(std::remove(registry->begin(), registry->end(), this), registry->end());
    }

    void* GetNativeHandle() const override { return const_cast<MockWindow*>(this); }
    std::uint32_t GetId() const override { return id; }
    void SetTitle(const char* t) override { title = t ? t : ""; }
    void Show() override { shown = true; }
    void Hide() override { shown = false; }
    void Raise() override { ++raises; }
    void SetPosition(int px, int py) override { x = px, y = py; }
    void GetPosition(int& px, int& py) const override { px = x, py = y; }
    void SetSize(int pw, int ph) override { w = pw, h = ph; }
    void GetSize(int& pw, int& ph) const override { pw = w, ph = h; }
    void GetSizeInPixels(int& pw, int& ph) const override
    {
        pw = static_cast<int>(static_cast<float>(w) * density);
        ph = static_cast<int>(static_cast<float>(h) * density);
    }
    float GetPixelDensity() const override { return density; }
    void SetMinimumSize(int, int) override {}
    bool SetMode(platform::WindowMode, const platform::DisplayMode*) override { return true; }
    platform::WindowMode GetMode() const override { return platform::WindowMode::Windowed; }
    void SetBordered(bool) override {}
    void SetResizable(bool) override {}
    void SetAlwaysOnTop(bool) override {}
    int GetDisplayIndex() const override { return 0; }
    bool HasInputFocus() const override { return focused; }
    bool IsMinimized() const override { return minimized; }
    void SetMouseGrab(bool) override {}
    void SetKeyboardGrab(bool) override {}
    bool SetOpacity(float alpha) override
    {
        opacity = alpha;
        return true;
    }
    float GetOpacity() const override { return opacity; }
    bool SetParent(IWindow* p) override
    {
        parent = p;
        return true;
    }
    bool CreateGLContext(const platform::GLContextDesc&) override { return true; }
    void DestroyGLContext() override {}
    void* GetGLContext() const override { return nullptr; }
    bool SetSwapInterval(int) override { return true; }
    bool MakeCurrent(bool) override
    {
        ++make_current;
        return true;
    }
    void SwapBuffers() override { ++swaps; }
};

struct MockInput final : platform::IInput
{
    bool keys[512]{};
    bool cursor_visible = true;
    bool captured = false;
    bool clickthrough = false;
    bool text_input = false;
    int capture_calls = 0, text_area_calls = 0, warps = 0;
    platform::SystemCursor cursor = platform::SystemCursor::Arrow;

    const bool* GetKeyboardState(int* numkeys) const override
    {
        if (numkeys)
            *numkeys = 512;
        return keys;
    }
    std::uint16_t GetModState() const override { return 0; }
    std::uint32_t GetKeyFromScancode(int scancode) const override { return static_cast<std::uint32_t>(scancode); }
    int GetScancodeFromKey(std::uint32_t keycode) const override { return static_cast<int>(keycode); }
    const char* GetScancodeName(int) const override { return ""; }
    const char* GetKeyName(std::uint32_t) const override { return ""; }
    std::uint32_t GetMouseState(float* x, float* y) const override
    {
        if (x)
            *x = 0.0f;
        if (y)
            *y = 0.0f;
        return 0;
    }
    bool SetRelativeMouseMode(platform::IWindow&, bool) override { return true; }
    bool GetRelativeMouseMode(const platform::IWindow&) const override { return false; }
    void WarpMouse(platform::IWindow&, float, float) override { ++warps; }
    void ShowCursor(bool show) override { cursor_visible = show; }
    bool IsCursorVisible() const override { return cursor_visible; }
    bool SetSystemCursor(platform::SystemCursor c) override
    {
        cursor = c;
        return true;
    }
    platform::SystemCursor GetSystemCursor() const override { return cursor; }
    bool CaptureMouse(bool enabled) override
    {
        ++capture_calls;
        captured = enabled;
        return true;
    }
    void SetMouseFocusClickthrough(bool enabled) override { clickthrough = enabled; }
    void StartTextInput(platform::IWindow&) override { text_input = true; }
    void StopTextInput(platform::IWindow&) override { text_input = false; }
    bool IsTextInputActive(const platform::IWindow&) const override { return text_input; }
    bool SetTextInputArea(platform::IWindow&, int, int, int, int, int) override
    {
        ++text_area_calls;
        return true;
    }
};

struct MockHost final : dt::IDevToolsHost
{
    MockWindow main_window{1};
    MockInput input;
    bool headless = false; // no window / input at all
    bool viewports = false;
    std::string clipboard;
    std::vector<dt::DevToolsState> state_changes;
    std::vector<MockWindow*> viewport_windows; // alive secondary windows
    std::vector<platform::WindowDesc> created;
    std::uint32_t next_id = 100;

    platform::IWindow* GetMainWindow() override { return headless ? nullptr : &main_window; }
    platform::IInput* GetInput() override { return headless ? nullptr : &input; }
    bool SetClipboardText(const char* utf8) override
    {
        clipboard = utf8 ? utf8 : "";
        return true;
    }
    bool GetClipboardText(std::string& out) override
    {
        out = clipboard;
        return true;
    }
    bool SupportsViewports() const override { return viewports; }
    std::vector<platform::DisplayInfo> GetDisplays() const override
    {
        std::vector<platform::DisplayInfo> displays(2);
        displays[0].id = 1;
        displays[0].width = 1920;
        displays[0].height = 1080;
        displays[1].id = 2;
        displays[1].x = 1920;
        displays[1].width = 1920;
        displays[1].height = 1080;
        displays[1].desktop.pixel_density = 2.0f;
        return displays;
    }
    std::unique_ptr<platform::IWindow> CreateViewportWindow(const platform::WindowDesc& desc) override
    {
        created.push_back(desc);
        auto window = std::make_unique<MockWindow>(next_id++);
        window->w = desc.width;
        window->h = desc.height;
        window->registry = &viewport_windows;
        viewport_windows.push_back(window.get());
        return window;
    }
    void OnDevToolsStateChanged(dt::DevToolsState state) override { state_changes.push_back(state); }
};

// Simple tool counting frames.
struct CountingTool final : dt::DevTool
{
    std::string name;
    int frames = 0;
    std::vector<std::string> applied;
    explicit CountingTool(std::string n) : name(std::move(n)) {}
    void on_tool_frame() override { ++frames; }
    const char* tool_name() const override { return name.c_str(); }
    void apply_setting(const char* line) override { applied.emplace_back(line); }
    void save_settings(ImGuiTextBuffer* buffer) const override { buffer->appendf("Frames=%d\n", frames); }
};

// No renderer: the test acts as one that accepts texture requests (ImGui 1.92 atlas) and,
// when asked, multi-viewport rendering.
void ActAsRenderer(dt::IDevTools& tools, bool viewports)
{
    ImGui::SetCurrentContext(tools.GetImGuiContext());
    ImGuiIO& io = ImGui::GetIO();
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    // Deterministic checks: every queued event lands in the next frame (no trickling).
    io.ConfigInputTrickleEventQueue = false;
    if (viewports)
        io.BackendFlags |= ImGuiBackendFlags_RendererHasViewports;
}

void RunFrame(dt::IDevTools& tools, const dt::DevFrameInfo& frame = {})
{
    tools.BeginFrame(frame);
    tools.DrawTools();
    tools.EndFrame();
}

dt::DevInputEvent KeyEvent(dt::DevInputEvent::Type type, int key)
{
    dt::DevInputEvent e;
    e.type = type;
    e.key = key;
    return e;
}

// --- IDevTools ---------------------------------------------------------------------------------

void test_lifecycle()
{
    MockHost host;
    std::unique_ptr<dt::IDevTools> tools = dt::CreateDevTools();
    CHECK(!tools->IsInitialized());
    CHECK(tools->GetImGuiContext() == nullptr);

    // Not initialised: every call is a no-op.
    RunFrame(*tools);
    CHECK_EQ(tools->GetFrameCount(), 0u);
    CHECK(!tools->HandleInput(KeyEvent(dt::DevInputEvent::Type::KeyDown, 4)));

    dt::TraceRing outer;
    dt::TraceRing* const previous = dt::SetTraceSink(&outer);

    dt::DevToolsDesc desc;
    desc.viewports = false;
    CHECK(tools->Initialize(host, desc));
    CHECK(!tools->Initialize(host, desc)); // already initialised
    CHECK(tools->IsInitialized());
    CHECK(tools->GetImGuiContext() != nullptr);
    CHECK(dt::GetTraceSink() == &tools->GetTraceRing());
    CHECK_EQ(tools->GetState(), dt::DevToolsState::Hidden);

    DBG_TRACE("test", "value %d", 42);
    std::vector<dt::TraceEntry> lines;
    CHECK_EQ(tools->GetTraceRing().Snapshot(lines), 1u);
    CHECK(lines.size() == 1 && std::string(lines[0].text) == "value 42" && std::string(lines[0].category) == "test");

    ActAsRenderer(*tools, false);
    dt::DevFrameInfo frame;
    frame.delta_time = 0.0f; // clamped
    RunFrame(*tools, frame);
    RunFrame(*tools);
    CHECK_EQ(tools->GetFrameCount(), 2u);
    CHECK_NEAR(ImGui::GetIO().DisplaySize.x, 1280.0, 0.01); // from the main window
    CHECK_NEAR(ImGui::GetIO().DisplaySize.y, 720.0, 0.01);
    CHECK(ImGui::GetIO().DeltaTime > 0.0f);

    // Explicit frame size and framebuffer scale beat the window.
    frame.display_width = 800;
    frame.display_height = 600;
    frame.framebuffer_scale = 2.0f;
    RunFrame(*tools, frame);
    CHECK_NEAR(ImGui::GetIO().DisplaySize.x, 800.0, 0.01);
    CHECK_NEAR(ImGui::GetIO().DisplayFramebufferScale.x, 2.0, 0.01);
    CHECK(ImGui::GetDrawData() != nullptr);

    // A frame left open by the caller is closed by Shutdown.
    tools->BeginFrame({});
    tools->Shutdown();
    CHECK(!tools->IsInitialized());
    CHECK(dt::GetTraceSink() == &outer); // previous sink restored
    tools->Shutdown();                   // twice: no-op

    // Re-initialisable.
    CHECK(tools->Initialize(host, desc));
    CHECK(tools->IsInitialized());
    tools.reset(); // destructor shuts down
    CHECK(dt::GetTraceSink() == &outer);
    dt::SetTraceSink(previous);
}

void test_headless_host()
{
    MockHost host;
    host.headless = true;
    host.viewports = true; // ignored: no main window / input
    std::unique_ptr<dt::IDevTools> tools = dt::CreateDevTools();
    CHECK(tools->Initialize(host, {}));
    ActAsRenderer(*tools, true);
    CHECK((ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable) == 0);
    tools->SetState(dt::DevToolsState::Full);
    dt::DevFrameInfo frame;
    frame.display_width = 640;
    frame.display_height = 480;
    RunFrame(*tools, frame);
    RunFrame(*tools, frame);
    CHECK_EQ(tools->GetFrameCount(), 2u);
    CHECK(tools->HandleInput(KeyEvent(dt::DevInputEvent::Type::KeyDown, 4)));
    tools->Shutdown();
}

void test_state_machine()
{
    MockHost host;
    std::unique_ptr<dt::IDevTools> tools = dt::CreateDevTools();
    dt::DevToolsDesc desc;
    desc.viewports = false;
    CHECK(tools->Initialize(host, desc));
    ActAsRenderer(*tools, false);

    CHECK_STR(dt::DevToolsStateName(dt::DevToolsState::Hidden), "Hidden");
    CHECK_STR(dt::DevToolsStateName(dt::DevToolsState::Full), "Full");
    CHECK_STR(dt::DevToolsStateName(dt::DevToolsState::Light), "Light");

    // No tool open: Hidden -> Full -> Hidden.
    tools->SwitchToNextState();
    CHECK_EQ(tools->GetState(), dt::DevToolsState::Full);
    CHECK(host.input.clickthrough);
    CHECK_EQ(tools->GetDefaultWindowFlags(), static_cast<int>(ImGuiWindowFlags_None));
    host.input.cursor = platform::SystemCursor::TextInput; // shape ImGui set while in Full
    tools->SwitchToNextState();
    CHECK_EQ(tools->GetState(), dt::DevToolsState::Hidden);
    CHECK(!host.input.clickthrough);
    CHECK(host.input.cursor == platform::SystemCursor::Arrow); // reset on leaving Full

    // Open tool: Hidden -> Full -> Light -> Hidden.
    CountingTool tool("Counter");
    tools->RegisterTool(tool);
    tool.set_open(true);
    tools->SwitchToNextState();
    tools->SwitchToNextState();
    CHECK_EQ(tools->GetState(), dt::DevToolsState::Light);
    const int light = tools->GetDefaultWindowFlags();
    CHECK((light & ImGuiWindowFlags_NoInputs) != 0);
    CHECK((light & ImGuiWindowFlags_NoDecoration) == ImGuiWindowFlags_NoDecoration);
    CHECK_EQ(tool.get_default_window_flags(), light);
    tools->SwitchToNextState();
    CHECK_EQ(tools->GetState(), dt::DevToolsState::Hidden);

    // Host saw every change once; SetState to the same state is silent.
    const std::vector<dt::DevToolsState> expected = {dt::DevToolsState::Full, dt::DevToolsState::Hidden,
                                                     dt::DevToolsState::Full, dt::DevToolsState::Light,
                                                     dt::DevToolsState::Hidden};
    CHECK(host.state_changes == expected);
    tools->SetState(dt::DevToolsState::Hidden);
    CHECK_EQ(host.state_changes.size(), expected.size());

    // Tools draw in Full and Light, not in Hidden.
    RunFrame(*tools);
    CHECK_EQ(tool.frames, 0);
    tools->SetState(dt::DevToolsState::Light);
    RunFrame(*tools);
    CHECK_EQ(tool.frames, 1);
    tools->SetState(dt::DevToolsState::Full);
    RunFrame(*tools); // menu bar + tool
    CHECK_EQ(tool.frames, 2);

    // Shutdown resets to Hidden.
    tools->Shutdown();
    CHECK_EQ(tools->GetState(), dt::DevToolsState::Hidden);
}

void test_input()
{
    MockHost host;
    std::unique_ptr<dt::IDevTools> tools = dt::CreateDevTools();
    dt::DevToolsDesc desc;
    desc.viewports = false;
    CHECK(tools->Initialize(host, desc));
    ActAsRenderer(*tools, false);
    using Type = dt::DevInputEvent::Type;

    constexpr int key_a = 4;       // SDL_SCANCODE_A
    constexpr int key_lctrl = 224; // SDL_SCANCODE_LCTRL
    constexpr int key_rctrl = 228; // SDL_SCANCODE_RCTRL

    // Hidden / Light: nothing consumed.
    CHECK(!tools->HandleInput(KeyEvent(Type::KeyDown, key_a)));
    tools->SetState(dt::DevToolsState::Light);
    CHECK(!tools->HandleInput(KeyEvent(Type::MouseDown, MOUSE_1)));

    // Focus is never consumed, in any state.
    dt::DevInputEvent focus;
    focus.type = Type::Focus;
    focus.focused = true;
    CHECK(!tools->HandleInput(focus));

    tools->SetState(dt::DevToolsState::Full);
    RunFrame(*tools);
    CHECK(tools->HandleInput(KeyEvent(Type::KeyDown, key_a)));
    CHECK(tools->HandleInput(KeyEvent(Type::KeyDown, key_lctrl)));
    CHECK(tools->HandleInput(KeyEvent(Type::KeyDown, key_rctrl)));
    CHECK(tools->HandleInput(KeyEvent(Type::KeyUp, key_lctrl))); // right Ctrl still held
    dt::DevInputEvent move;
    move.type = Type::MouseMove;
    move.x = 100.0f;
    move.y = 50.0f;
    CHECK(tools->HandleInput(move));
    CHECK(tools->HandleInput(KeyEvent(Type::MouseDown, MOUSE_1)));
    CHECK(tools->HandleInput(KeyEvent(Type::MouseDown, 12345))); // unknown button: still consumed
    dt::DevInputEvent wheel;
    wheel.type = Type::MouseWheel;
    wheel.y = 1.0f;
    CHECK(tools->HandleInput(wheel));
    dt::DevInputEvent text;
    text.type = Type::Text;
    text.text = "x";
    CHECK(tools->HandleInput(text));

    tools->BeginFrame({});
    CHECK(ImGui::IsKeyDown(ImGuiKey_A));
    if (ImGui::GetIO().ConfigMacOSXBehaviors)
    {
        // macOS ImGui swaps Ctrl <-> Super and remaps Ctrl+LeftClick -> RightClick.
        CHECK(ImGui::GetIO().KeySuper);
        CHECK(ImGui::IsKeyDown(ImGuiKey_RightSuper));
        CHECK(ImGui::IsMouseDown(ImGuiMouseButton_Right));
    }
    else
    {
        CHECK(ImGui::GetIO().KeyCtrl); // RCtrl keeps the modifier after LCtrl went up
        CHECK(ImGui::IsKeyDown(ImGuiKey_RightCtrl));
        CHECK(ImGui::IsMouseDown(ImGuiMouseButton_Left));
    }
    CHECK_NEAR(ImGui::GetIO().MousePos.x, 100.0, 0.01);
    tools->DrawTools();
    tools->EndFrame();

    // Leaving Full releases everything the devtools held.
    tools->SetState(dt::DevToolsState::Light);
    CHECK(!host.input.clickthrough);
    CHECK(!host.input.text_input);
    tools->BeginFrame({});
    CHECK(!ImGui::IsKeyDown(ImGuiKey_A));
    CHECK(!ImGui::IsKeyDown(ImGuiKey_RightCtrl));
    CHECK(!ImGui::IsKeyDown(ImGuiKey_RightSuper));
    CHECK(!ImGui::IsMouseDown(ImGuiMouseButton_Left));
    CHECK(!ImGui::IsMouseDown(ImGuiMouseButton_Right));
    tools->EndFrame();

    // Clipboard goes through the host.
    ImGui::SetClipboardText("from imgui");
    CHECK_STR(host.clipboard, "from imgui");
    host.clipboard = "from host";
    CHECK_STR(ImGui::GetClipboardText(), "from host");

    // Window enter / leave of an unknown window: ignored, never consumed.
    tools->SetState(dt::DevToolsState::Full);
    dt::DevInputEvent enter;
    enter.type = Type::MouseEnter;
    enter.window_id = 999;
    CHECK(!tools->HandleInput(enter));
    tools->OnAppActivate(false);
    tools->Shutdown();
}

void test_viewports()
{
    MockHost host;
    host.viewports = true;
    std::unique_ptr<dt::IDevTools> tools = dt::CreateDevTools();
    CHECK(tools->Initialize(host, {}));
    ActAsRenderer(*tools, true);
    ImGuiIO& io = ImGui::GetIO();
    CHECK((io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable) != 0);
    CHECK((io.BackendFlags & ImGuiBackendFlags_PlatformHasViewports) != 0);
    CHECK_EQ(ImGui::GetPlatformIO().Monitors.Size, 2);
    CHECK_NEAR(ImGui::GetPlatformIO().Monitors[1].DpiScale, 2.0, 0.01);
    CHECK(ImGui::GetMainViewport()->PlatformHandle == &host.main_window);

    // A window on the second monitor gets its own viewport -> one secondary OS window.
    struct FarTool final : dt::DevTool
    {
        void on_tool_frame() override
        {
            if (!is_open())
                return;
            ImGui::SetNextWindowPos(ImVec2(2400.0f, 200.0f));
            ImGui::SetNextWindowSize(ImVec2(300.0f, 200.0f));
            if (ImGui::Begin("Far tool", &get_open_state(), get_default_window_flags()))
                ImGui::TextUnformatted("on monitor 2");
            ImGui::End();
        }
        const char* tool_name() const override { return "Far tool"; }
    } far_tool;
    tools->RegisterTool(far_tool);
    far_tool.set_open(true);
    tools->SetState(dt::DevToolsState::Full);

    for (int i = 0; i < 3; ++i)
    {
        RunFrame(*tools);
        ImGui::RenderPlatformWindowsDefault();
    }
    CHECK_EQ(host.created.size(), 1u);
    CHECK_EQ(host.viewport_windows.size(), 1u);
    if (host.viewport_windows.size() == 1)
    {
        MockWindow& window = *host.viewport_windows[0];
        CHECK(window.shown);
        CHECK_EQ(window.x, 2400);
        CHECK_EQ(window.w, 300);
        CHECK(window.swaps > 0);
        CHECK(window.make_current > 0);
        CHECK(host.created[0].opengl);
        CHECK(host.created[0].hidden);

        // Mouse enter on a devtools window is tracked, never consumed.
        dt::DevInputEvent enter;
        enter.type = dt::DevInputEvent::Type::MouseEnter;
        enter.window_id = window.id;
        CHECK(!tools->HandleInput(enter));
        enter.type = dt::DevInputEvent::Type::MouseLeave;
        CHECK(!tools->HandleInput(enter));

        // Drag: a held button captures the mouse across OS windows, release frees it.
        CHECK(tools->HandleInput(KeyEvent(dt::DevInputEvent::Type::MouseDown, MOUSE_1)));
        RunFrame(*tools);
        CHECK(host.input.captured);
        CHECK(tools->HandleInput(KeyEvent(dt::DevInputEvent::Type::MouseUp, MOUSE_1)));
        RunFrame(*tools);
        CHECK(!host.input.captured);
    }

    // Closing the tool destroys its OS window; Shutdown destroys the rest.
    far_tool.set_open(false);
    for (int i = 0; i < 4; ++i) // ImGui drops a viewport after 2 inactive frames
        RunFrame(*tools);
    CHECK(host.viewport_windows.empty());
    far_tool.set_open(true);
    RunFrame(*tools);
    tools->Shutdown();
    CHECK(host.viewport_windows.empty());
}

void test_registry_and_settings()
{
    MockHost host;
    std::unique_ptr<dt::IDevTools> a = dt::CreateDevTools();
    std::unique_ptr<dt::IDevTools> b = dt::CreateDevTools();
    dt::DevToolsDesc desc;
    desc.viewports = false;
    CHECK(a->Initialize(host, desc));

    CountingTool zeta("Zeta");
    {
        CountingTool alpha("Alpha");
        a->RegisterTool(zeta);
        a->RegisterTool(alpha);
        a->RegisterTool(alpha); // idempotent
        CHECK_EQ(a->GetToolCount(), 2u);
        CHECK(a->FindTool("Alpha") == &alpha);
        CHECK(a->FindTool("missing") == nullptr);
        CHECK(a->FindTool(nullptr) == nullptr);
        CHECK(alpha.owner() == a.get());
        CHECK(!a->IsAnyToolOpen());
        alpha.set_open(true);
        CHECK(a->IsAnyToolOpen());

        // Moving to another service.
        b->RegisterTool(alpha);
        CHECK(alpha.owner() == b.get());
        CHECK_EQ(a->GetToolCount(), 1u);
        CHECK_EQ(b->GetToolCount(), 1u);
    } // alpha unregisters itself
    CHECK_EQ(b->GetToolCount(), 0u);

    // Ini round trip through the "[OpenXRay][<tool>]" settings handler.
    ImGui::SetCurrentContext(a->GetImGuiContext());
    zeta.frames = 7;
    const std::string ini = ImGui::SaveIniSettingsToMemory();
    CHECK(ini.find("[OpenXRay][Zeta]\nFrames=7\n") != std::string::npos);
    ImGui::LoadIniSettingsFromMemory("[OpenXRay][Zeta]\nFrames=3\n");
    CHECK(zeta.applied.size() == 1 && zeta.applied[0] == "Frames=3");

    // RendererPlayground persists Open / LastTab / FlipY.
    struct NullRenderer final : dt::IRendererDebugHost
    {
        const char* GetRendererName() const override { return "null"; }
        dt::RendererFrameStats GetFrameStats() const override { return {}; }
        dt::RendererGLState GetGLState() const override { return {}; }
        dt::GLErrorRing* GetGLErrorRing() override { return nullptr; }
        void EnumerateRenderTargets(std::vector<dt::RenderTargetInfo>&) const override {}
        dt::RendererDebugToggles* GetDebugToggles() override { return nullptr; }
        bool SupportsShaderHotReload() const override { return false; }
        void GetShaderChanges(std::vector<dt::ShaderChangeEntry>&) const override {}
        void ClearShaderChanges() override {}
        bool RequestShaderReload() override { return false; }
        std::string GetShaderCachePath() const override { return {}; }
    } renderer;
    {
        dt::RendererPlayground playground(renderer);
        a->RegisterTool(playground);
        ImGui::LoadIniSettingsFromMemory("[OpenXRay][Renderer Playground]\nOpen=1\nLastTab=4\nFlipY=0\n");
        CHECK(playground.is_open());
        CHECK_EQ(playground.last_tab(), dt::RendererPlayground::Tab::PipelineToggles);
        CHECK(!playground.flip_y());
        const std::string saved = ImGui::SaveIniSettingsToMemory();
        CHECK(saved.find("[OpenXRay][Renderer Playground]\nOpen=1\nLastTab=4\nFlipY=0\n") != std::string::npos);
    }
    CHECK_EQ(a->GetToolCount(), 1u);

    // Tools outlive the context: Shutdown keeps them registered, the destructor detaches them.
    a->Shutdown();
    CHECK_EQ(a->GetToolCount(), 1u);
    CHECK(zeta.owner() == a.get());
    a.reset();
    CHECK(zeta.owner() == nullptr);
}

// --- panels ------------------------------------------------------------------------------------

struct MockRenderer final : dt::IRendererDebugHost
{
    dt::GLErrorRing ring;
    dt::RendererDebugToggles toggles;
    std::vector<dt::ShaderChangeEntry> changes{{"shaders/gpu/deffer_base.ps", 1700000000}};
    int reloads = 0;

    const char* GetRendererName() const override { return "mock-gl"; }
    dt::RendererFrameStats GetFrameStats() const override
    {
        dt::RendererFrameStats s;
        s.fps = 60.0f;
        s.draw_calls = 1234;
        return s;
    }
    dt::RendererGLState GetGLState() const override { return {1, 2, 3, 4}; }
    dt::GLErrorRing* GetGLErrorRing() override { return &ring; }
    void EnumerateRenderTargets(std::vector<dt::RenderTargetInfo>& out) const override
    {
        out.clear();
        dt::RenderTargetInfo rt;
        rt.name = "$user$albedo";
        rt.width = 1920;
        rt.height = 1080;
        rt.color_texture = 7;
        rt.has_color = true;
        out.push_back(rt);
        rt.name = "$user$depth";
        rt.has_color = false;
        rt.has_depth = true;
        out.push_back(rt);
    }
    dt::RendererDebugToggles* GetDebugToggles() override { return &toggles; }
    bool SupportsShaderHotReload() const override { return true; }
    void GetShaderChanges(std::vector<dt::ShaderChangeEntry>& out) const override { out = changes; }
    void ClearShaderChanges() override { changes.clear(); }
    bool RequestShaderReload() override { return ++reloads > 0; }
    std::string GetShaderCachePath() const override { return "/tmp/shaders_cache"; }
};

void test_gl_error_ring()
{
    dt::GLErrorRing ring;
    std::vector<dt::GLErrorEntry> out;
    CHECK_EQ(ring.Snapshot(out), 0u);
    CHECK(out.empty());

    ring.Push(0x0500, "glEnable(x)", "a.cpp", 10, 1);
    ring.Push(0x0502, "glDraw(y)", "b.cpp", 20, 2);
    CHECK_EQ(ring.Snapshot(out), 2u);
    CHECK(out.size() == 2 && out[0].error == 0x0500u && out[1].line == 20);

    // Overflow keeps the newest `capacity`, oldest first.
    for (std::uint32_t i = 0; i < dt::GLErrorRing::capacity + 10; ++i)
        ring.Push(i, "e", "f.cpp", static_cast<int>(i), 100 + i);
    CHECK_EQ(ring.Total(), dt::GLErrorRing::capacity + 12);
    CHECK_EQ(ring.Size(), dt::GLErrorRing::capacity);
    ring.Snapshot(out);
    CHECK_EQ(out.size(), static_cast<std::size_t>(dt::GLErrorRing::capacity));
    CHECK_EQ(out.front().error, 10u);
    CHECK_EQ(out.back().error, dt::GLErrorRing::capacity + 9);
    ring.Clear();
    CHECK_EQ(ring.Size(), 0u);
    CHECK_EQ(ring.Snapshot(out), 0u);
}

void test_trace_ring()
{
    dt::TraceRing ring;
    dt::TraceRing* const previous = dt::SetTraceSink(&ring);
    CHECK(dt::GetTraceSink() == &ring);
    for (int i = 0; i < static_cast<int>(dt::TraceRing::capacity) + 5; ++i)
        DBG_TRACE("a-very-long-category-name", "line %d %s", i, std::string(300, 'x').c_str());
    std::vector<dt::TraceEntry> out;
    CHECK_EQ(ring.Snapshot(out), dt::TraceRing::capacity + 5);
    CHECK_EQ(out.size(), dt::TraceRing::capacity);
    CHECK_EQ(out.front().sequence, 6u);
    CHECK_EQ(std::string(out.front().category).size(), sizeof(dt::TraceEntry::category) - 1); // truncated
    CHECK_EQ(std::string(out.back().text).size(), sizeof(dt::TraceEntry::text) - 1);
    CHECK(dt::SetTraceSink(previous) == &ring);
    DBG_TRACE("x", "no sink"); // detached: dropped
    CHECK_EQ(ring.Total(), dt::TraceRing::capacity + 5);
}

struct MockWeather final : dt::IWeatherDebugSource
{
    bool available = true;
    float probe = 0.0f;
    int resets = 0;
    bool GetWeatherGateSnapshot(dt::WeatherGateSnapshot& out) const override
    {
        if (!available)
            return false;
        out.weather = "w_rain1";
        out.rain_density = 0.8f;
        out.sky_probe = probe;
        out.rain_visible = probe > 0.5f;
        out.born_attempts = 200;
        out.born_rejected = 50;
        return true;
    }
    void ResetCounters() override { ++resets; }
};

struct MockALife final : dt::IALifeDebugDataSource
{
    bool available = true;
    bool IsAvailable() const override { return available; }
    dt::ALifeSummary GetSummary() const override
    {
        dt::ALifeSummary s;
        s.objects_total = 3;
        s.objects_online = 2;
        s.actor_level = "l01_escape";
        s.switch_distance = 150.0f;
        return s;
    }
    void EnumerateObjects(std::vector<dt::ALifeObjectInfo>& out) const override
    {
        out.clear();
        auto add = [&out](std::uint16_t id, const char* name, const char* section, bool online)
        {
            dt::ALifeObjectInfo o;
            o.id = id;
            o.name = name;
            o.section = section;
            o.level = "l01_escape";
            o.online = online;
            out.push_back(o);
        };
        add(0, "actor", "actor", true);
        add(1, "esc_wolf", "stalker_wolf", true);
        add(2, "esc_stash", "inventory_box", false);
    }
};

void test_panels()
{
    // Weather Gate: history ring + reject ratio.
    MockWeather weather;
    dt::WeatherGatePanel gate(weather);
    CHECK(!gate.has_data());
    for (int i = 0; i < static_cast<int>(dt::WeatherGatePanel::history_size) + 3; ++i)
    {
        weather.probe = static_cast<float>(i);
        CHECK(gate.Sample());
    }
    CHECK(gate.has_data());
    CHECK_EQ(gate.history_count(), dt::WeatherGatePanel::history_size);
    const std::vector<float> history = gate.sky_probe_history();
    CHECK_NEAR(history.front(), 3.0, 1e-6);
    CHECK_NEAR(history.back(), static_cast<double>(dt::WeatherGatePanel::history_size + 2), 1e-6);
    CHECK_NEAR(dt::WeatherGatePanel::RejectRatio(gate.last()), 0.25, 1e-6);
    CHECK_NEAR(dt::WeatherGatePanel::RejectRatio({}), 0.0, 1e-6);
    weather.available = false;
    CHECK(!gate.Sample());
    CHECK(!gate.has_data());

    // A-Life Inspector: case-insensitive filter on name / section, online only.
    MockALife alife;
    dt::ALifeInspector inspector(alife);
    CHECK_EQ(inspector.Refresh(), 3u);
    inspector.set_filter("WOLF");
    CHECK_EQ(inspector.Refresh(), 1u);
    CHECK(inspector.visible().size() == 1 && inspector.visible()[0]->id == 1);
    inspector.set_filter("");
    inspector.set_online_only(true);
    CHECK_EQ(inspector.Refresh(), 2u);
    inspector.set_filter("box");
    CHECK_EQ(inspector.Refresh(), 0u);
    alife.available = false;
    CHECK_EQ(inspector.Refresh(), 0u);
    alife.available = true;
    inspector.set_filter("");
    inspector.set_online_only(false);

    // Renderer Playground helpers.
    MockRenderer renderer;
    dt::RendererPlayground playground(renderer);
    std::vector<dt::RenderTargetInfo> targets;
    renderer.EnumerateRenderTargets(targets);
    CHECK(playground.find_selected(targets) == nullptr);
    playground.select_render_target("$user$depth");
    const dt::RenderTargetInfo* selected = playground.find_selected(targets);
    CHECK(selected && selected->has_depth);
    playground.select_render_target("gone");
    CHECK(playground.find_selected(targets) == nullptr);
    const auto flipped = dt::RendererPlayground::PreviewUV(true);
    CHECK_NEAR(flipped.v0, 1.0, 1e-6);
    CHECK_NEAR(flipped.v1, 0.0, 1e-6);
    CHECK_NEAR(dt::RendererPlayground::PreviewUV(false).v0, 0.0, 1e-6);
    renderer.ring.Push(0x0506, "glClear", "r.cpp", 5, 9);

    // Smoke: every panel drawn open, in Full and Light, over a few frames.
    MockHost host;
    std::unique_ptr<dt::IDevTools> tools = dt::CreateDevTools();
    dt::DevToolsDesc desc;
    desc.viewports = false;
    CHECK(tools->Initialize(host, desc));
    ActAsRenderer(*tools, false);
    weather.available = true;
    tools->RegisterTool(gate);
    tools->RegisterTool(inspector);
    tools->RegisterTool(playground);
    gate.set_open(true);
    inspector.set_open(true);
    playground.set_open(true);
    tools->SetState(dt::DevToolsState::Full);
    for (int i = 0; i < 4; ++i)
        RunFrame(*tools);
    tools->SetState(dt::DevToolsState::Light);
    RunFrame(*tools);
    CHECK_EQ(tools->GetFrameCount(), 5u);
    CHECK(gate.has_data());
    CHECK_EQ(inspector.visible().size(), 3u); // refreshed by on_tool_frame
    CHECK_EQ(playground.last_tab(), dt::RendererPlayground::Tab::FrameStats);
    tools->Shutdown();
    CHECK_EQ(tools->GetToolCount(), 3u);
}

// --- BuildInfo ---------------------------------------------------------------------------------

void test_build_info()
{
    CHECK_STR(dt::GetForkVersion(), XRAY_TEST_FORK_VERSION);
    CHECK_STR(dt::FormatBuildVersion("1.6.02.dev", "a8711035f0", 912), "1.6.02.dev (a871103, build 912)");
    CHECK_STR(dt::FormatBuildVersion("1.6.02.dev", "a8711035f0", 0), "1.6.02.dev (a871103)");
    CHECK_STR(dt::FormatBuildVersion("1.6.02.dev", "", 912), "1.6.02.dev (build 912)");
    CHECK_STR(dt::FormatBuildVersion("1.6.02.dev", "unknown", 0), "1.6.02.dev"); // not hex
    CHECK_STR(dt::FormatBuildVersion("1.6.02.dev", "abc", 0), "1.6.02.dev");     // too short
    CHECK_STR(dt::FormatBuildVersion("", "", 0), "unknown");

    const std::string version = dt::GetBuildVersionString();
    CHECK_EQ(version.rfind(XRAY_TEST_FORK_VERSION, 0), 0u); // starts with the fork version
    const char* commit = xrCore::GetBuildCommit();
    CHECK_STR(version, dt::FormatBuildVersion(XRAY_TEST_FORK_VERSION, commit ? commit : "", Core.GetBuildId()));
}

// --- archives ----------------------------------------------------------------------------------

// Every regular file under `root`, relative path -> content.
std::map<std::string, std::string> ReadTree(const fs::path& root)
{
    std::map<std::string, std::string> files;
    for (const auto& entry : fs::recursive_directory_iterator(root))
    {
        if (entry.is_regular_file())
            files[fs::relative(entry.path(), root).generic_string()] = xr_test::ReadFile(entry.path());
    }
    return files;
}

void BuildSourceTree(const fs::path& src)
{
    fs::create_directories(src / "config" / "weathers");
    fs::create_directories(src / "textures" / "lod");
    fs::create_directories(src / "empty_dir");
    std::string ltx;
    for (int i = 0; i < 400; ++i)
        ltx += "[section_" + std::to_string(i) + "]\r\nvalue = " + std::to_string(i % 7) + "\r\n";
    xr_test::WriteFile(src / "config" / "system.ltx", ltx);               // compressed (.ltx)
    xr_test::WriteFile(src / "config" / "weathers" / "w_rain1.ltx", ltx); // alias of system.ltx
    xr_test::WriteFile(src / "config" / "ui.xml", "<w><x/></w>");         // tiny .xml
    std::string binary(70000, '\0');
    for (std::size_t i = 0; i < binary.size(); ++i)
        binary[i] = static_cast<char>((i * 2654435761u) >> 13);
    xr_test::WriteFile(src / "level.geom", binary);                               // stored
    xr_test::WriteFile(src / "empty.ogg", "");                                    // zero bytes
    xr_test::WriteFile(src / "notes.txt", "legacy-skipped");                      // testSKIP
    xr_test::WriteFile(src / "textures" / "lod" / "lod_tree.dds", "skipped too"); // textures\lod\ skipped
}

void test_archive_helpers()
{
    CHECK_STR(ar::ToArchiveName("/config/system.ltx"), "config\\system.ltx");
    CHECK_EQ(ar::ToRelativePath("config\\system.ltx"), fs::path("config/system.ltx"));
    CHECK(ar::IsSafeEntryName("config\\system.ltx"));
    CHECK(!ar::IsSafeEntryName("..\\etc\\passwd"));
    CHECK(!ar::IsSafeEntryName("config\\..\\..\\x"));
    CHECK(!ar::IsSafeEntryName("\\abs"));
    CHECK(!ar::IsSafeEntryName("c:\\x"));
    CHECK(!ar::IsSafeEntryName(""));
    CHECK(ar::MatchesPattern("Movie.OGM", "*.ogm"));
    CHECK(ar::MatchesPattern("a1.bak", "a?.bak"));
    CHECK(!ar::MatchesPattern("a.bak", "*.ogm"));
    CHECK(ar::IsLegacySkipped("notes.txt"));
    CHECK(ar::IsLegacySkipped("textures\\lod\\x.dds"));
    CHECK(ar::IsLegacySkipped("levels\\l01\\build.cform"));
    CHECK(!ar::IsLegacySkipped("levels\\l01\\build.lights"));
    CHECK(!ar::IsLegacySkipped("config\\system.ltx"));
    CHECK(ar::ShouldCompress("config\\system.ltx", ar::Compression::Best));
    CHECK(ar::ShouldCompress("scripts\\a.script", ar::Compression::Fast));
    CHECK(!ar::ShouldCompress("config\\system.ltx", ar::Compression::Store));
    CHECK(!ar::ShouldCompress("level.geom", ar::Compression::Best));
}

void test_archive_round_trip(const fs::path& base)
{
    const fs::path src = base / "src";
    BuildSourceTree(src);

    for (const ar::Compression mode : {ar::Compression::Best, ar::Compression::Fast, ar::Compression::Store})
    {
        const std::string tag = std::to_string(static_cast<int>(mode));
        ar::PackJob job;
        job.root = src;
        job.mode = mode;
        job.header_ini = "[header]\r\nentry_point = $fs_root$\r\n";
        ar::ScanFolder(src, "", {}, job.files, job.folders);
        CHECK(std::find(job.files.begin(), job.files.end(), "notes.txt") == job.files.end());
        CHECK(std::find(job.folders.begin(), job.folders.end(), "empty_dir\\") != job.folders.end());

        ar::PackStats stats;
        std::vector<fs::path> volumes;
        std::string error;
        const bool packed = ar::Pack(
            job, [&](int index) { return base / ("test" + tag + ".db" + std::to_string(index)); }, stats, volumes,
            error);
        CHECK(packed);
        if (!packed)
        {
            std::fprintf(stderr, "  pack: %s\n", error.c_str());
            continue;
        }
        CHECK_EQ(volumes.size(), 1u);
        CHECK_EQ(stats.files, 5u);
        CHECK(stats.aliased >= 1); // w_rain1.ltx == system.ltx
        if (mode == ar::Compression::Store)
            CHECK_EQ(stats.compressed, 0u);
        else
            CHECK(stats.compressed >= 1);

        ar::Reader reader;
        CHECK(reader.Open(volumes[0], error));
        CHECK_STR(reader.HeaderIni(), job.header_ini);
        const ar::Entry* system = reader.Find("CONFIG\\System.ltx"); // case-insensitive
        CHECK(system != nullptr);
        if (system)
        {
            CHECK(mode == ar::Compression::Store ? system->is_stored() : !system->is_stored());
            std::vector<std::uint8_t> data;
            CHECK(reader.Extract(*system, data, error));
            CHECK(ar::Reader::CrcMatches(*system, data));
            CHECK_EQ(std::string(data.begin(), data.end()), xr_test::ReadFile(src / "config" / "system.ltx"));
        }

        const fs::path out = base / ("out" + tag);
        ar::UnpackStats unpack;
        CHECK(ar::Unpack(volumes[0], out, unpack, error));
        CHECK_EQ(unpack.files, 5u);
        CHECK_EQ(unpack.errors, 0u);
        CHECK_EQ(unpack.crc_mismatches, 0u);
        CHECK(fs::is_directory(out / "empty_dir"));

        std::map<std::string, std::string> expected = ReadTree(src);
        expected.erase("notes.txt");
        expected.erase("textures/lod/lod_tree.dds");
        CHECK(ReadTree(out) == expected);
    }

    // Volume split: a tiny limit spreads payloads over several volumes, each readable alone.
    {
        ar::PackJob job;
        job.root = src;
        job.mode = ar::Compression::Store;
        job.volume_size = 1024;
        ar::ScanFolder(src, "", {}, job.files, job.folders);
        ar::PackStats stats;
        std::vector<fs::path> volumes;
        std::string error;
        CHECK(ar::Pack(
            job, [&](int index) { return base / ("split.db" + std::to_string(index)); }, stats, volumes, error));
        CHECK(volumes.size() >= 2);
        std::size_t files = 0;
        for (const fs::path& volume : volumes)
        {
            ar::UnpackStats unpack;
            CHECK(ar::Unpack(volume, base / "split_out", unpack, error));
            files += unpack.files;
        }
        CHECK(files >= 4u);
    }

    // Corrupt archive: refused, not crashed.
    {
        xr_test::WriteFile(base / "garbage.db", std::string(64, '\x7f'));
        ar::Reader reader;
        std::string error;
        CHECK(!reader.Open(base / "garbage.db", error));
        CHECK(!error.empty());
        ar::UnpackStats unpack;
        CHECK(!ar::Unpack(base / "missing.db", base / "none", unpack, error));
    }

    // Folder diff (`xrCompress -diff`): changed and new files only.
    {
        const fs::path old_dir = base / "diff_old";
        const fs::path new_dir = base / "diff_new";
        fs::create_directories(old_dir / "config");
        fs::create_directories(new_dir / "config");
        xr_test::WriteFile(old_dir / "config" / "same.ltx", "a = 1\r\n");
        xr_test::WriteFile(new_dir / "config" / "same.ltx", "a = 1\r\n");
        xr_test::WriteFile(old_dir / "config" / "changed.ltx", "a = 1\r\n");
        xr_test::WriteFile(new_dir / "config" / "changed.ltx", "a = 2\r\n");
        xr_test::WriteFile(new_dir / "config" / "added.ltx", "b = 1\r\n");
        const std::vector<std::string> diff = ar::DiffFolders(new_dir, old_dir, {});
        const std::vector<std::string> expected = {"config\\added.ltx", "config\\changed.ltx"};
        CHECK(diff == expected);
        std::string error;
        CHECK_EQ(ar::CopyFiles(new_dir, base / "diff_out", diff, error), 2u);
        CHECK_STR(xr_test::ReadFile(base / "diff_out" / "config" / "changed.ltx"), "a = 2\r\n");
    }
}

void put_le32(std::string& out, std::uint32_t v)
{
    for (int shift = 0; shift < 32; shift += 8)
        out.push_back(static_cast<char>((v >> shift) & 0xffu));
}

// Hand-made archive: chunk 0 with `payload`, then an uncompressed chunk 1 holding one record.
std::string MakeRawArchive(const std::string& name, std::uint32_t size_real, std::uint32_t size_compr,
                           const std::string& payload)
{
    std::string file;
    put_le32(file, ar::chunk_data);
    put_le32(file, static_cast<std::uint32_t>(payload.size()));
    const auto ptr = static_cast<std::uint32_t>(file.size());
    file += payload;

    std::string table;
    const auto record = static_cast<std::uint16_t>(name.size() + 16);
    table.push_back(static_cast<char>(record & 0xffu));
    table.push_back(static_cast<char>(record >> 8));
    put_le32(table, size_real);
    put_le32(table, size_compr);
    put_le32(table, 0); // crc
    table += name;
    put_le32(table, ptr);

    put_le32(file, ar::chunk_file_table);
    put_le32(file, static_cast<std::uint32_t>(table.size()));
    file += table;
    return file;
}

// Entry names >= max_entry_name (engine string_path) and corrupt size_real headers are refused.
void test_archive_limits(const fs::path& base)
{
    const std::string at_limit(ar::max_entry_name, 'a');
    const std::string below_limit(ar::max_entry_name - 1, 'b');
    const std::string data = "payload";

    // Writer: a name of max_entry_name chars fails with an error, one char shorter is fine.
    {
        ar::Writer writer;
        std::string error;
        CHECK(writer.Open(base / "names.db", "", ar::Compression::Store, error));
        CHECK(!writer.AddFile(at_limit, data.data(), data.size(), error));
        CHECK(error.find("name too long") != std::string::npos);
        error.clear();
        CHECK(writer.AddFile(below_limit, data.data(), data.size(), error));
        CHECK(writer.Close(error));

        ar::Reader reader;
        CHECK(reader.Open(base / "names.db", error));
        CHECK_EQ(reader.Entries().size(), 1u);
        CHECK(reader.Find(below_limit) != nullptr);
        CHECK(reader.Find(at_limit) == nullptr);
    }

    // Reader: a crafted table with a max_entry_name-char record is rejected on Open.
    {
        xr_test::WriteFile(base / "long_name.db", MakeRawArchive(at_limit, 4, 4, "ABCD"));
        ar::Reader reader;
        std::string error;
        CHECK(!reader.Open(base / "long_name.db", error));
        CHECK(error.find("entry name") != std::string::npos);

        xr_test::WriteFile(base / "ok_name.db", MakeRawArchive(below_limit, 4, 4, "ABCD"));
        error.clear();
        CHECK(reader.Open(base / "ok_name.db", error));
    }

    // Reader: an LZ-packed file table whose 4-byte size header claims 2 / 2.5 / 4 GiB (or 0, or a
    // truncated header) is refused before the LZ decoder allocates anything. 0x80000000+ is negative
    // as int, which the decoder's own check let through.
    for (const std::uint32_t declared : {0x7FFFFFFFu, 0x80000000u, 0xA0000000u, 0xFFFFFFFFu, 0u})
    {
        std::string file;
        std::string chunk;
        put_le32(chunk, declared);
        chunk += std::string(12, '\x5a'); // a few bytes of "LZ stream"
        put_le32(file, ar::chunk_file_table | ar::compress_mark);
        put_le32(file, static_cast<std::uint32_t>(chunk.size()));
        file += chunk;
        const fs::path archive = base / ("lz_header_" + std::to_string(declared) + ".db");
        xr_test::WriteFile(archive, file);
        ar::Reader reader;
        std::string error;
        CHECK(!reader.Open(archive, error));
        CHECK(error.find("corrupt LZ chunk") != std::string::npos);
    }
    {
        std::string file;
        put_le32(file, ar::chunk_file_table | ar::compress_mark);
        put_le32(file, 2);
        file += std::string("\x10\x00", 2); // 2 bytes: not even a size header
        xr_test::WriteFile(base / "lz_short.db", file);
        ar::Reader reader;
        std::string error;
        CHECK(!reader.Open(base / "lz_short.db", error));
        CHECK(error.find("corrupt LZ chunk") != std::string::npos);
    }

    // Reader: a "compressed" entry claiming ~3.75 GB unpacked fails before allocating; a stored
    // entry claiming more bytes than the archive holds fails on the range check.
    {
        xr_test::WriteFile(base / "huge_real.db", MakeRawArchive("big.ltx", 0xF0000000u, 4, "ABCD"));
        ar::Reader reader;
        std::string error;
        CHECK(reader.Open(base / "huge_real.db", error));
        CHECK_EQ(reader.Entries().size(), 1u);
        if (!reader.Entries().empty())
        {
            std::vector<std::uint8_t> out;
            CHECK(!reader.Extract(reader.Entries()[0], out, error));
            CHECK(error.find("size_real") != std::string::npos);
            CHECK(out.empty());
        }

        xr_test::WriteFile(base / "huge_stored.db", MakeRawArchive("big.geom", 0xF0000000u, 0xF0000000u, "ABCD"));
        error.clear();
        CHECK(reader.Open(base / "huge_stored.db", error));
        if (!reader.Entries().empty())
        {
            std::vector<std::uint8_t> out;
            CHECK(!reader.Extract(reader.Entries()[0], out, error));
            CHECK(error.find("outside the archive") != std::string::npos);
        }
    }
}

// The real executables: xrCompress <dir> -> <dir>.pack_#0, xrUnpack <archive> <out>.
void test_cli_round_trip(const fs::path& base)
{
    const fs::path src = base / "cli_src";
    BuildSourceTree(src);
    const std::string quiet = " >/dev/null 2>&1";

    const std::string compress = std::string("\"") + XRAY_TEST_XRCOMPRESS + "\" \"" + src.string() + "\" -fast";
    CHECK_EQ(std::system((compress + quiet).c_str()), 0);
    const fs::path archive = base / "cli_src.pack_#0";
    CHECK(fs::exists(archive));

    const std::string list = std::string("\"") + XRAY_TEST_XRUNPACK + "\" --list \"" + archive.string() + "\"";
    CHECK_EQ(std::system((list + quiet).c_str()), 0);

    const fs::path out = base / "cli_out";
    const std::string unpack =
        std::string("\"") + XRAY_TEST_XRUNPACK + "\" \"" + archive.string() + "\" \"" + out.string() + "\"";
    CHECK_EQ(std::system((unpack + quiet).c_str()), 0);

    std::map<std::string, std::string> expected = ReadTree(src);
    expected.erase("notes.txt");
    expected.erase("textures/lod/lod_tree.dds");
    CHECK(ReadTree(out) == expected);

    // Bad usage / missing input: non-zero exit codes.
    CHECK(std::system((std::string("\"") + XRAY_TEST_XRUNPACK + "\"" + quiet).c_str()) != 0);
    CHECK(std::system((std::string("\"") + XRAY_TEST_XRCOMPRESS + "\" \"" + (base / "missing").string() + "\"" + quiet)
                          .c_str()) != 0);
}
} // namespace

int main()
{
    Core.Initialize("devtools", "", /*init_fs=*/false);

    test_gl_error_ring();
    test_trace_ring();
    test_build_info();
    test_lifecycle();
    test_headless_host();
    test_state_machine();
    test_input();
    test_viewports();
    test_registry_and_settings();
    test_panels();

    test_archive_helpers();
    {
        xr_test::TempDir root("devtools");
        CHECK(root.ok());
        if (root.ok())
        {
            test_archive_round_trip(root.path());
            test_archive_limits(root.path());
            test_cli_round_trip(root.path());
        }
    }

    Core._destroy();
    return xr_test::finish("devtools_service");
}
