#pragma once

// L2 `ui_core` (M3.5 #37): canonical contract of the UI core service.
//
// Lifecycle (main thread):
//   1. L3 installs the engine services: xray::ui::InstallContext(ctx) (`xrEngine/UIHost.cpp`,
//      from CEngine::Initialize()); after CRenderDevice::Create() it resolves the HiDPI
//      display_scale against the real window (UpdateDisplayScale), before the UI core exists;
//   2. the game module creates the legacy `UICore` (it implements IUICore and registers itself
//      as CurrentCore()); widgets are created and drawn;
//   3. the engine forwards device / UI resets: BroadcastDeviceReset() / BroadcastUIReset() reach
//      UICore and every reset listener of the module (fonts, cursor, text lines, debugger);
//   4. the game module deletes UICore; L3 calls RemoveContext() on shutdown.
// The legacy widget API stays public under `include/xrUICore/` for L4 until M4.1.

#include "ui_core/UIContext.hpp"
#include "ui_core/UIScale.hpp"

#include "xrCore/_rect.h"
#include "xrCore/_vector2.h"

#include <cstddef>

namespace xray::ui
{
class IUICore
{
public:
    virtual ~IUICore() = default;

    virtual void OnDeviceReset() = 0;
    virtual void OnUIReset() = 0;

    // HiDPI scale (#101) the layout was last computed with (UIContext::display_scale).
    [[nodiscard]] virtual float DisplayScale() const noexcept = 0;
    // Layout of the 1024x768 canvas on the current render target.
    [[nodiscard]] virtual const UILayout& Layout() const noexcept = 0;
    // Logical UI units -> render pixels (identity while drawing LIT points).
    virtual void ClientToScreenScaled(Fvector2& src_and_dest) const = 0;

    // Scissor stack in logical UI units; nested rects are intersected with the top one unless
    // `overlapped`.
    virtual void PushScissor(const Frect& rect, bool overlapped = false) = 0;
    virtual void PopScissor() = 0;
    [[nodiscard]] virtual std::size_t ScissorDepth() const noexcept = 0;

    virtual void RenderFont() = 0;
};

// Engine services. InstallContext() R_ASSERTs ctx.complete(); RemoveContext() clears it.
void InstallContext(const UIContext& ctx) noexcept;
void RemoveContext() noexcept;
[[nodiscard]] bool HasContext() noexcept;
// Installed services; R_ASSERT when missing.
[[nodiscard]] const UIContext& Context() noexcept;
// Engine frame state of the installed hooks (time, frame, render target size).
[[nodiscard]] inline UIFrameState FrameState()
{
    return Context().hooks->Frame();
}
// Updates UIContext::display_scale (host, before BroadcastDeviceReset()).
void SetDisplayScale(float display_scale) noexcept;

// Host path of `ui_scale` and window changes: ResolveDisplayScale(configured, sizes...) into
// UIContext::display_scale. Returns true when the stored scale changed, i.e. a live UICore
// needs a device + UI reset to relayout and rebuild its fonts. No context: false.
bool UpdateDisplayScale(float configured, int pixel_width, int pixel_height, int logical_width,
                        int logical_height) noexcept;

// The live core (nullptr outside 2..4 of the lifecycle).
[[nodiscard]] IUICore* CurrentCore() noexcept;

// Reset notifications inside the module (replaces the engine's CDeviceResetNotifier /
// CUIResetNotifier for ui_core types). Listeners register on construction, in order;
// listeners added during a broadcast are not called by it, removed ones are skipped.
class DeviceResetListener
{
public:
    DeviceResetListener();
    DeviceResetListener(const DeviceResetListener&);
    DeviceResetListener& operator=(const DeviceResetListener&) { return *this; }
    virtual ~DeviceResetListener();

    virtual void OnDeviceReset() = 0;
};

class UIResetListener
{
public:
    UIResetListener();
    UIResetListener(const UIResetListener&);
    UIResetListener& operator=(const UIResetListener&) { return *this; }
    virtual ~UIResetListener();

    virtual void OnUIReset() = 0;
};

void BroadcastDeviceReset();
void BroadcastUIReset();
} // namespace xray::ui
