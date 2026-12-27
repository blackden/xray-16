# Module: platform (Layer L1)

## Purpose
OS boundary of the engine: process lifecycle, event pump, displays, windows with
their OpenGL context, keyboard/mouse/text input, clipboard, message boxes and
hardware gamma — behind `IPlatform`, `IWindow`, `IInput`. CMake `STATIC` target
`xrPlatform` (`src/platform/`). The only engine module that owns SDL3 as a
dependency; L0 reaches it through `core::PlatformHooks` (inversion), never by
include.

## Allowed Dependencies
- Lower layers: L0 `core` (`PUBLIC xrCore`), L0 `math` (`PUBLIC xrMiscMath`).
- External libraries: `SDL3::SDL3` (`PRIVATE`; `cmake/XRay.SDL3.cmake`: system
  SDL3 >= 3.2 or pinned release-3.4.22 built static), macOS `CoreGraphics`
  (`PRIVATE`, gamma transfer table).
- Forbidden: `vfs`, `cdb`, `materials`, L2–L4 headers, `xrAPI`/`GEnv`,
  `Externals/imgui`, `${XRAY_SOURCE_DIR}/src` root includes. Public headers
  carry no SDL types (`void*` handles, SDL3 numeric scancodes/keycodes).

## Backends
| name    | dir            | video / GL | notes |
|---------|----------------|------------|-------|
| `macos` | `src/macos/` + `src/sdl/` | SDL3 Cocoa | gamma via `CGSetDisplayTransferByTable` |
| `linux` | `src/linux/` + `src/sdl/` | SDL3 X11/Wayland | no hardware gamma (SDL3 dropped it) |
| `null`  | `src/null/`    | none | headless: in-memory clipboard, stderr dialogs, empty keyboard, no displays |

Selection (`Platform.hpp`): `-platform <macos|linux|null>` wins; `-headless`
or `-dedicated` → `null`; otherwise the native backend.

`null` is for tools and tests. The engine (`xr_3da`) cannot run on it: the only
renderer is GL and needs a window, and there is no dedicated-server build.
`CApplication::SelectPlatform()` rejects `null` before any init: one line on
stderr, `entry_point` returns `EXIT_FAILURE` (no `R_ASSERT`, no abort, no SDL
call). `CRenderDevice::FillVideoModes()` also returns empty, terminated token
lists on `null` instead of calling `SDL_GetDisplays()`.

## Public Contract (`include/platform/`)
- `Platform.hpp`: `AvailableBackends()`, `DefaultBackend()`, `BackendName()`,
  `ParseBackend()`, `SelectBackend(cmdline)`, `CreatePlatform(backend)`.
- `IPlatform.hpp`: `IPlatform` — `Initialize`/`Shutdown`, `InstallCoreHooks`,
  `PumpEvents`, `QuitRequested`/`RequestQuit`, paths, clipboard, `ShowMessage`
  (SDL3 dialogs truncate long messages via `TruncateAlertMessage`; Cancel unbinds
  `Esc`/`Enter` so key presses never abort), `GetDisplays`, `CreateWindow`,
  `WrapWindow`, `GetInput`, `SetGammaRamp`.
- `IWindow.hpp`: `IWindow` — native handle (`SDL_Window*` / `nullptr`), id,
  title, show/hide/raise, position, logical size vs `GetSizeInPixels()`,
  `SetMode(Windowed|Borderless|Fullscreen, DisplayMode*)`, borders, resizable,
  always-on-top, display index, focus/minimized, mouse/keyboard grab, GL
  context (`CreateGLContext`, `MakeCurrent`, `SetSwapInterval`, `SwapBuffers`).
  `WindowDesc`, `DisplayMode`, `DisplayInfo`, `GLContextDesc`.
- `IInput.hpp`: `IInput` — keyboard state by scancode, mod state, key/scancode
  names, mouse state, relative mode (per window), warp, cursor visibility,
  per-window text input (SDL3 `SDL_StartTextInput(window)`).
- `DisplayMath.hpp` (#27; pure, no SDL, no state): `NormalizeRefreshRate(hz)`
  (whole Hz for `vid_mode`, rounds 59.94 → 60, below 1 Hz → 60);
  `SelectClosestDisplayMode(modes, target)` (index or -1; keys |dw|+|dh|, then
  refresh, then pixel density — target density <= 0 = native, highest wins
  (Retina 2x); `SetMode` and the engine pass the desktop density; ties keep
  the earlier mode);
  `ComputeFramebufferScale(pixels, logical)` (1 when a size is not positive);
  `IsMainWindow`/`IsMainWindowId` (null/0 main window never matches);
  `MinimizeOnFocusLoss(backend, mode)` (never on `macos`/`null`, never
  windowed); `CanGrabMouseNow(mode, focus, minimized, buttons, in_client)`
  (windowed waits for released buttons and cursor in client area);
  `ClampWindowSizeToBounds(size, usable)` (per axis, never grows, bound <= 0 =
  unknown); `WindowPolicyFor(backend)` — `macos`: never borderless at creation
  (Cocoa pins FullScreenNone), high pixel density, fullscreen = desktop Space;
  `linux`/`null`: SDL2 parity; `ResolveWindowMode` (macOS `Fullscreen` →
  `Borderless`; `SdlWindow::SetMode` applies it, no exclusive CGDisplayMode);
  `ResolveRenderTargetSize` (fullscreen honors `vid_mode`; windowed tracks
  drawable); `FullscreenSpaceState`, `AdvanceSpaceStateOnCommand`, and
  `ReconcileFullscreenSpace` (guard async macOS Space transitions).
- `TextInput.hpp` (#27): `ScrollAccumulator`, `SanitizeTextInput`, `Utf8ToCp1251`,
  `IsStaleTextEvent`.
- `AlertFormat.hpp` (#51; pure, headless): `TruncateAlertMessage(msg, maxLines=16, maxBytes=1024)`
  (UTF-8 codepoint-safe, trims `\r`, appends `... (truncated; full trace in log)`).

## Engine wiring (M2.4)
- `CApplication` (`xrEngine/x_ray.cpp`) owns `std::unique_ptr<IPlatform>`:
  `SelectPlatform` (in `xr_3da` `entry_point`) → `CreatePlatform` →
  `Initialize` → `InstallCoreHooks` → `Device.SetPlatform()`; shutdown runs
  after `Core._destroy()`.
- `CRenderDevice` owns the main `IWindow` (`Device.GetWindow()`), keeps
  `m_sdlWnd` as the raw handle for legacy SDL3 call sites, forwards gamma
  (`Device.SetGammaRamp`, used by `xrRender/xr_effgamma.cpp`).
- `CApplication::Run` loops on `IPlatform::QuitRequested()`;
  `CEngine::OnEvent(eQuit)` calls `RequestQuit()`.
- `CInput` uses `IInput` for relative mouse, cursor, warp and text input;
  event draining (`SDL_PeepEvents`) and gamepads stay SDL3-direct in
  `xrEngine` until M3 moves events behind `platform`. Text input requested
  before the window exists is started on the next `OnAppActivate`.
- Two units: `psDeviceMode` and `m_rcWindowClient` are logical points (window,
  mouse, UI cursor, ImGui); `dwWidth/dwHeight` and `CHW::GetSurfaceSize()` are
  drawable pixels, set at the end of `UpdateWindowProps()`. macOS windows stay
  resizable; windowed sizes clamp to the usable display area.
- `xrEngine` links `PUBLIC xrPlatform SDL3::SDL3`: L2–L4 legacy code
  (`xrUICore`, `xrGame`, `xrRender*`) still sees SDL3 headers through it.

## SDL2 → SDL3 notes (engine-visible)
- Displays are `SDL_DisplayID`; `psDeviceMode.Monitor` stays an index
  (`xray::sdl3::DisplayIdAt` / `DisplayIndexOf` in `xrEngine/Device_mode.cpp`).
  `CRenderDevice` remembers the id of its display: hot-plug re-points the
  index at it, and only removal or rotation of that display resets the device
  (its removal falls back to the primary display).
- Fullscreen lookups count HiDPI modes in both places
  (`platform::fullscreen_includes_high_density`: `SdlWindow::SetMode` and
  `CRenderDevice::SelectResolution`).
- Window/display sub-events are separate event types; `RESIZED` and
  `SIZE_CHANGED` merged; `CLOSE` → `CLOSE_REQUESTED`.
- Media scancodes renamed (`AUDIONEXT` → `MEDIA_NEXT_TRACK`, …) and renumbered;
  `WWW`/`MAIL`/`CALCULATOR`/`COMPUTER`/`BRIGHTNESS*`/`DISPLAYSWITCH`/
  `KBDILLUM*`/`APP1`/`APP2` removed from the bind tables (binds are stored by
  name; `user.ltx` binds to those keys are dropped, others keep working). Lua
  keeps their `DIK_keys` constants (`DIK_NUMPAD_WWW`, `DIK_APP1`, …) as
  `SDL_SCANCODE_UNKNOWN` (0): never `nil`, never matches a key event.
- Gamepad buttons follow `SDL_GamepadButton` up to `TOUCHPAD`; `MISC2..6`
  are ignored.
- `SDL_SetWindowGammaRamp` is gone: see Backends.

## Invariants & Ownership
- One `IPlatform` per process, created on the main thread before any window,
  destroyed last (after every `IWindow`; `CRenderDevice::Destroy` resets the
  window even when the device never became ready).
- All `IPlatform`/`IWindow`/`IInput` calls are main-thread only, except
  `core::PlatformHooks::pump_events`, which is also main-thread (TaskManager
  pumps while the main thread waits).
- `InstallCoreHooks()` points `core::PlatformHooks` at this instance;
  `Shutdown()` clears them, so L0 falls back to headless behaviour.
- `WrapWindow()` borrows (does not destroy); `CreateWindow()` owns.
- `null` never touches SDL: no `SDL_Init`, no SDL symbols called.
- Build hygiene: `cxx_std_20` (`PUBLIC`), `-Wall -Wextra -Werror` (`PRIVATE`).

## Verification
- Build: `xr-dev build linux-headless-debug --target xrPlatform --jobs 2 --errors-only`
- Graph: `xr-dev graph platform` → `target_layer: L1`, `cmake_links: xrCore,
  xrMiscMath` (public; SDL3 is `PRIVATE`), `forbidden_includes_total: 0`,
  `has_root_src_include: false`, no singletons.
- Stale API check: `rg -n "<SDL\.h>|SDL_GL_GetDrawableSize\(|SDL_SetWindowGammaRamp\(|SDL_GameController" src/ --glob '!src/Externals/**'`
  → no hits (mentions of SDL2 names remain only in comments).
- Unit tests: `ctest -R platform` (labels `l1;platform`, aggregate target
  `l1_tests`), run by `xr-dev test --headless` (`linux-headless-debug`) and
  `xr-dev test --asan` (`linux-asan-ubsan`). `platform_backend`
  (`tests/platform/platform_backend_test.cpp`): `SelectBackend` flag table,
  `null` window mode/size/id bookkeeping, `null` input and clipboard
  round-trip. Also registered: `platform_display_math`, `platform_text_input`
  (`DisplayMath.hpp`, `TextInput.hpp`).
  Build one: `xr-dev build linux-headless-debug --target platform_backend --jobs 2 --errors-only`.
- Live oracle: macOS `xr-dev mac verify` (window, fullscreen switch, gamma,
  text input in console); Linux X11 run with `-platform linux`.
