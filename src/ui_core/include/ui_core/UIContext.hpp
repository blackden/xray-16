#pragma once

// L2 `ui_core` (M3.5 #37): the service table the engine injects into the UI.
//
// ui_core depends only on L0 (xrCore, xrVfs, xrMiscMath) and L1 `platform` data headers; every
// engine service it used through globals (Device, Console, pInput, GEnv.UIRender, LALib,
// StringTable(), g_pGamePersistent, the editor/ImGui) arrives here as a narrow interface. L3
// (`xrEngine/UIHost.cpp`) implements the table over the engine and installs it with
// xray::ui::InstallContext() before the game module creates UICore; tests install mocks.
// All pointers are non-owning; `debug` may be null.

#include "ui_core/IUIDebugInspector.hpp"
#include "ui_core/IUIFont.hpp"
#include "ui_core/IUIInputSource.hpp"
#include "ui_core/IUIRenderBackend.hpp"

#include "xrCore/xr_types.h"
#include "xrCore/xrstring.h"

#include <memory>

struct xr_token;
class CUIDebugger;

namespace xray::ui
{
// Console variables and commands (L3: CConsole).
class IUIConsoleSink
{
public:
    virtual ~IUIConsoleSink() = default;

    virtual void Execute(pcstr command) = 0;
    [[nodiscard]] virtual pcstr GetString(pcstr name) const = 0;
    virtual int GetInteger(pcstr name, int& min, int& max) const = 0;
    virtual float GetFloat(pcstr name, float& min, float& max) const = 0;
    [[nodiscard]] virtual bool GetBool(pcstr name) const = 0;
    [[nodiscard]] virtual pcstr GetToken(pcstr name) const = 0;
    [[nodiscard]] virtual const xr_token* GetXRToken(pcstr name) const = 0;
};

// Localised strings (L3: CStringTable).
class IUIStringTable
{
public:
    virtual ~IUIStringTable() = default;

    [[nodiscard]] virtual shared_str Translate(const shared_str& id) const = 0;
};

// One light (colour) animation (L3: CLAItem).
class IUILightAnim
{
public:
    virtual ~IUILightAnim() = default;

    virtual u32 CalculateRGB(float time, int& frame) const = 0;
    virtual u32 CalculateBGR(float time, int& frame) const = 0;
    [[nodiscard]] virtual float Length_sec() const = 0;
};

// Light animation library (L3: LALib). Returned objects live as long as the library.
class ILightAnimSource
{
public:
    virtual ~ILightAnimSource() = default;

    [[nodiscard]] virtual const IUILightAnim* Find(pcstr name) = 0;
};

// One 2D UI sound (L3: ref_sound).
class IUISound
{
public:
    virtual ~IUISound() = default;

    virtual void Play2D() = 0;
};

class IUISoundSink
{
public:
    virtual ~IUISoundSink() = default;

    // The engine host always returns an object; it plays nothing when the sound could not be
    // loaded (no sound device / missing file). Other sinks (tests) may return nullptr: callers
    // check the pointer before Play2D().
    [[nodiscard]] virtual std::unique_ptr<IUISound> CreateSound(pcstr name) = 0;
};

// Per-frame engine state the widgets read (L3: CRenderDevice).
struct UIFrameState
{
    u32 width{1024}; // render target (drawable) pixels
    u32 height{768};
    u32 logical_width{1024}; // window client area, logical points (mouse coordinates)
    u32 logical_height{768};
    bool cursor_fits_display{true}; // the client area fits on the window's display
    u32 time_global{};              // ms, scaled by the time factor
    u32 time_continual{};           // ms, wall clock
    u32 frame{};
    float time_delta{}; // s
    float time_factor{1.0f};
    bool rendering{}; // inside the engine's render pass (L3: g_bRendering); debug checks only
};

// Called by the engine render sequence (L3: pureRender adapter).
class IUIRenderable
{
public:
    virtual ~IUIRenderable() = default;

    virtual void OnRender() = 0;
};

class UIEngineHooks
{
public:
    virtual ~UIEngineHooks() = default;

    [[nodiscard]] virtual UIFrameState Frame() const = 0;
    // Re-reads window metrics (client rect, display bounds) before Frame().
    virtual void RefreshWindowMetrics() = 0;

    virtual void AddRenderable(IUIRenderable& renderable, int priority) = 0;
    virtual void RemoveRenderable(IUIRenderable& renderable) = 0;

    // Broadcasts "UI reset" (style change / reload) to every UI reset notifier.
    virtual void RequestUIReset() = 0;

    // The UI debugger state of the live UICore (nullptr when it goes away); the engine shows it in
    // its developer tools.
    virtual void AttachDebugger(CUIDebugger* debugger) = 0;
};

struct UIContext
{
    IUIRenderBackend* render{};
    IUIFontFactory* fonts{};
    IUISoundSink* sound{};
    IUIInputSource* input{};
    IUIConsoleSink* console{};
    ILightAnimSource* light_anims{};
    IUIStringTable* strings{};
    UIEngineHooks* hooks{};
    IUIDebugInspector* debug{}; // optional

    // HiDPI UI scale (#101): window backing pixel ratio (when `display_scale_auto` is true) or
    // the explicit `ui_scale` override (when false). 1 on a 1x display; 2 on Retina by default.
    // The host updates both via UpdateDisplayScale() after the window exists; UICore reads
    // `display_scale` on device reset, and CFontManager uses EffectiveFontScale() so auto mode
    // does not double-scale fonts on top of physical ComputeLayout() and `texture1600`.
    float display_scale{1.0f};
    bool display_scale_auto{true};

    // True when every mandatory service is set.
    [[nodiscard]] bool complete() const noexcept
    {
        return render && fonts && sound && input && console && light_anims && strings && hooks;
    }
};
} // namespace xray::ui
