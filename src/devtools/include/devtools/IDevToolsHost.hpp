#pragma once

// L2 `devtools` (M3.6 #38): what the ImGui dev-tools service needs from the engine, injected by L3.
// Replaces the direct SDL / Cocoa / `Device` calls of the legacy `Device_imgui.cpp` and
// `editor_base_input.cpp` (#210): clipboard, IME, cursor, mouse capture and secondary
// (multi-viewport) OS windows all go through L1 `platform::IWindow` / `platform::IInput`.
// Header-only contract: devtools never links the SDL backend (`xrPlatformHeaders` only).

#include "platform/IInput.hpp"
#include "platform/IWindow.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace xray::devtools
{
// Hidden: nothing drawn, no input. Full: menu bar + tools, devtools own keyboard and mouse.
// Light: open tools drawn transparent and click-through, the game keeps its input.
enum class DevToolsState : std::uint8_t
{
    Hidden,
    Full,
    Light,
};

const char* DevToolsStateName(DevToolsState state) noexcept;

class IDevToolsHost
{
public:
    virtual ~IDevToolsHost() = default;

    // Main game window and input; nullptr when there is none (headless tests).
    virtual platform::IWindow* GetMainWindow() = 0;
    virtual platform::IInput* GetInput() = 0;

    // UTF-8 clipboard (`IPlatform::SetClipboardText` / `GetClipboardText`).
    virtual bool SetClipboardText(const char* utf8) = 0;
    virtual bool GetClipboardText(std::string& out) = 0;

    // Multi-viewport support. false keeps every ImGui window inside the main window.
    virtual bool SupportsViewports() const = 0;
    // Monitors for ImGui popup placement (`IPlatform::GetDisplays`); must not be empty with viewports.
    virtual std::vector<platform::DisplayInfo> GetDisplays() const = 0;
    // One secondary OS window per ImGui viewport (`IPlatform::CreateWindow`). The render backend
    // attaches its GL surface through `ImGuiPlatformIO::Renderer_*` (wired by L3).
    virtual std::unique_ptr<platform::IWindow> CreateViewportWindow(const platform::WindowDesc& desc) = 0;

    // Called after every state change. Full: L3 releases its game mouse grab; Hidden / Light: re-grab.
    virtual void OnDevToolsStateChanged(DevToolsState state) = 0;

    // Extra "File" menu items owned by the engine (console, statistics), drawn inside
    // ImGui::BeginMenu("File") in the Full state. Default: none.
    virtual void DrawFileMenuItems() {}
};
} // namespace xray::devtools
