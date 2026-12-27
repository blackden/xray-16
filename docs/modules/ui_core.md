# Module: ui_core (Layer L2)

## Purpose
The engine's 2D UI core: windows and widgets (`CUIWindow`, statics, buttons,
lists, edit boxes, scroll views, tabs, …), XML layout (`CUIXml`,
`CUIXmlInitBase`), texture atlas lookup (`CUITextureMaster`), focus, styles,
fonts, cursor, the 1024x768 layout math and the HiDPI UI scale (#101). Every
engine service the UI needs is injected through `xray::ui::UIContext`. CMake
`STATIC` target `xrUICore` (name kept for consumers), sources in `src/ui_core/`
(moved from `src/xrUICore/`, M3.5 #37).

## Allowed Dependencies
- Lower layers (`PUBLIC`): L0 `core` (`xrCore`), `vfs` (`xrVfs`), `math`
  (`xrMiscMath`); L1 `platform` **data headers only**
  (`platform/InputCodes.hpp`, `platform/InputActions.hpp`) through the
  `INTERFACE` target `xrPlatformHeaders` (no link to the SDL backend).
- External libraries: none.
- Forbidden: L2 peers (`render` / `Include/xrRender`, `audio` / `xrSound`,
  `scripting` / `xrScriptEngine` / luabind, `physics`), L3 `xrEngine`
  (`Device`, `Console`, `pInput`, `CGameFont`, `LALib`, `StringTable()`,
  `g_pGamePersistent`), `xrAPI` / `GEnv`, ImGui, L4 `xrGame`,
  `${XRAY_SOURCE_DIR}/src` root includes.
- Build flags: `cxx_std_20` (`PUBLIC`), `-Wall -Wextra -Werror` (`PRIVATE`),
  `PURE_DYNAMIC_CAST`, precompiled header `src/pch.hpp`.

## Public Contract (`include/`)
- `ui_core/IUICore.hpp` (canonical): `IUICore` — `OnDeviceReset()`,
  `OnUIReset()`, `DisplayScale()`, `Layout()`, `ClientToScreenScaled()`,
  scissor stack (`PushScissor`/`PopScissor`/`ScissorDepth`), `RenderFont()`.
  Free functions `InstallContext()`, `RemoveContext()`, `HasContext()`,
  `Context()`, `FrameState()`, `SetDisplayScale()`, `UpdateDisplayScale()`,
  `CurrentCore()`;
  in-module reset listeners `DeviceResetListener` / `UIResetListener` with
  `BroadcastDeviceReset()` / `BroadcastUIReset()`.
- `ui_core/UIContext.hpp`: the injected service table (all non-owning):

  | Field | Interface | L3 implementation (`xrEngine/UIHost.cpp`) |
  |---|---|---|
  | `render` | `IUIRenderBackend` | `IUIRender` + `FactoryPtr<IUIShader>` |
  | `fonts` | `IUIFontFactory` → `IUIFont` | `CGameFont` |
  | `sound` | `IUISoundSink` → `IUISound` | `ref_sound` (2D) |
  | `input` | `IUIInputSource`, `IUILineEdit` | `CInput`, key bindings, `line_edit_control` |
  | `console` | `IUIConsoleSink` | `CConsole` |
  | `light_anims` | `ILightAnimSource` → `IUILightAnim` | `LALib` / `CLAItem` |
  | `strings` | `IUIStringTable` | `CStringTable` |
  | `hooks` | `UIEngineHooks` (`UIFrameState`, renderables, UI reset, debugger) | `CRenderDevice`, `pureRender` |
  | `debug` (optional) | `IUIDebugInspector` | ImGui (not in `MASTER_GOLD`) |

  Plus `display_scale` (HiDPI factor) and `complete()` (all mandatory set).
- `ui_core/UIScale.hpp`: pure layout math — `UI_BASE_WIDTH/HEIGHT`
  (1024x768), `ComputeLayout()` → `UILayout {scale_x, scale_y, widescreen,
  kx}`, `ResolveDisplayScale()`, `ScaleFontPixels()`, `FontScale()`,
  `MIN/MAX_DISPLAY_SCALE` (0.5 / 4).
- `ui_core/IUIRenderBackend.hpp`: opaque `IUIShaderResource` behind the value
  handle `ShaderHandle` (legacy `ui_shader`): lazily created on first use, so
  handles may exist before `InstallContext()`; copy = deep copy.
- `ui_core/IUIFont.hpp`: `IUIFont` (`xrEngine/IGameFont.hpp` derives
  `IGameFont` from it; Lua still sees it as `CGameFont`), `IUIFontFactory`.
  `GetFontName()` is a non-pure debug hook (`""` unless DEBUG `CGameFont`).
  `SetScale()`/`GetScale()` scale glyph quads, advances, `SizeOf_()`,
  wrapping and `GetHeight()`; `Initialize()` resets the scale to 1.
- `ui_core/IUIInputSource.hpp`, `ui_core/IUIDebugInspector.hpp`: see table.
- `xrUICore/*.h` (transitional, for L4 until M4.1): the legacy widget API
  (`UICore` in `ui_base.h`, `Windows/`, `Static/`, `Buttons/`, `XML/`, …).
  `src/UICoreInternal.hpp` is private.

## HiDPI UI scale (`ui_scale`, #101)
- The UI is authored on a 1024x768 logical canvas; `ComputeLayout()` maps it
  to the render target and picks widescreen (`*_16.xml`, aspect > 4:3 + 0.01)
  with horizontal squeeze `kx`.
- `display_scale` = drawable pixels per logical point. It never changes the
  logical canvas or aspect math; it scales only pixel fonts.
- Canonical UTF-8 (#144): `CUILines::SetText()` normalizes via
  `NormalizeToUtf8()`; ellipsis (`+4` buffer), multi-color wrapping (dynamic
  markers), password masking, and `CUICustomEdit` scrolling snap to UTF-8
  boundaries. `CGameFont` (L3) bakes `$game_fonts$` TTF faces when `ui_vector_fonts=1`.
- Fonts (`CFontManager::InitializeFont`): `IUIFont::SetScale(FontScale(...))`.
  Device-independent fonts (`size` = fraction of the render height,
  `SetHeightI`) keep scale 1. Pixel fonts get `display_scale`, times
  `size / texture height` when `fonts.ltx` sets `size` (1x pixels).
  `SetHeight()` stays device-independent only (`VERIFY` in `CGameFont`).
- Console `ui_scale` (L3, `0..4`): `> 0` user factor; `<= 0` (default) auto =
  drawable/logical height ratio of the main `IWindow`, else width ratio,
  else 1; clamped to `[0.5, 4]`, NaN/inf → 1. Headless: pixels = logical → 1.
- Startup: `InstallUIHost()` runs before the window exists (1x);
  `CApplication` calls `RefreshUIDisplayScale()` right after `device.Create()`,
  before `UICore` / fonts are built, so Retina is scaled from the first frame.
- Runtime: `ui_scale` → `RefreshUIDisplayScale()` → `UpdateDisplayScale()`;
  only when the *resolved* scale changes: `BroadcastDeviceReset()` (layout) +
  `RequestUIReset()` (fonts). Device resets refresh the scale and layout;
  fonts follow on the next UI reset.

## Engine wiring (M3.5 #37)
- `CEngine::Initialize()` → `InstallUIHost()` (installs the context, 1x
  `display_scale` until the window exists, bridges engine device/UI resets into
  `Broadcast*Reset()`); `CEngine::Destroy()` → `RemoveUIHost()` (drops the
  bridge, renderables and light animations, then `RemoveContext()`).
- L4 owns the Lua bindings: `src/xrGame/ui_core_script_export.{h,cpp}` holds
  one proxy export struct per widget class (`CUIWindowScriptExport`, …), since
  ui_core does not depend on `scripting`; L4 classes name the proxies as
  script export dependencies.

## Invariants & Ownership
- Main thread only. Order: `InstallContext()` → game module creates `UICore`
  (registers as `CurrentCore()`, owned by the game module via `GEnv.UI`) →
  widgets live → game deletes `UICore` → `RemoveContext()`.
  `InstallContext()` `R_ASSERT`s `complete()`; `Context()` `R_ASSERT`s presence.
- `~UICore()` clears `CurrentCore()` last: its cursor and fonts still reach it
  through `UI()` while they are destroyed. Windows that outlive `UICore` skip
  the debugger unregister.
- No L3 globals: render-pass state comes from `UIFrameState::rendering`
  (debug `VERIFY`s only); the global `g_current_font_scale` is never touched.
- `CUIWindow` owns children attached with `SetAutoDelete(true)`:
  `DetachChild()` / the parent's destructor `xr_delete` them; children without
  auto-delete stay owned by the creator (usually a member). Detach a window
  before its owner deletes it.
- Fonts: created and destroyed through `IUIFontFactory`, held by
  `CFontManager`. Sounds: `std::unique_ptr<IUISound>`; the engine host always
  returns an object (silent without a sound device), other sinks may return
  `nullptr` (callers check). Light animations live as long as the source.
- Reset listeners register in construction order; listeners added during a
  broadcast are not called by it, removed ones are skipped.
- `debug == nullptr` is valid (tests, `MASTER_GOLD`): widgets skip inspector
  output.

## DAG rules
- `xrUICore` links only `xrCore`, `xrVfs`, `xrMiscMath` and the header-only
  `xrPlatformHeaders`. No `#include` of `xrEngine/`,
  `xrRender/`, `xrSound/`, `xrScriptEngine/`, `imgui`, `xrAPI/`.
- New engine needs → a new narrow interface in `UIContext`, implemented in
  L3 `UIHost.cpp` and mocked in `tests/ui_core/`; never a global.
- Lua export of a widget → `src/xrGame/ui_core_script_export.cpp`, not
  ui_core.

## Verification
- Unit tests: `ctest -L ui_core` (`tests/ui_core/ui_core_test.cpp`, label
  `l2`): context install/remove, `ShaderHandle`, reset listeners, layout math
  (4:3, widescreen), display scale math (auto, user, clamp, NaN),
  `UpdateDisplayScale()` (`ui_scale 0` / explicit / unchanged), `FontScale()`,
  `UICore` lifecycle + scissor stack + font scales (1x, Retina start, runtime
  change; never `SetHeight` on pixel fonts) on a scratch `$game_config$` tree.
  Mock services; no engine, render or game data.
- Layer graph: `xr-dev graph ui_core` — `0` forbidden includes, `0` singleton
  references, `has_root_src_include: false`.
- Build: `xr-dev build linux-headless-debug --target xrUICore --target
  xrEngine --errors-only`; full `xr-dev test --headless`.

## Open items
- M4.1: L4 moves to `IUICore` / `UIContext`; the `xrUICore/*.h` surface
  shrinks; `GEnv.UI` ownership moves to `EngineContext::ui`.
