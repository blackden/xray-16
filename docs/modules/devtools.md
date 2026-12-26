# Module: devtools (Layer L2)

## Purpose
Developer tooling outside the game loop: the ImGui dev-tools service
(`IDevTools`: Hidden / Full / Light state machine, tool registry, ImGui
platform layer incl. multi-viewport OS windows), the tool panels (Renderer
Playground, Weather Gate, A-Life Inspector), `DBG_TRACE` / Tracy helpers, the
fork version string (`BuildInfo`) and the archive tools `xrCompress` /
`xrUnpack`. Engine data reaches it only through injected interfaces. Sources in
`src/devtools/` (M3.6 #38); `xrCompress` moved here from `src/utils/xrCompress`.

## CMake targets
| Target | Kind | Content |
|---|---|---|
| `xrDevTools` | `STATIC` | `include/devtools/*`, `src/*.cpp` |
| `xrDevToolsArchive` | `STATIC` | `tools/archive/` — `.db` / `.xdb` writer, reader, diff |
| `xrCompress` | executable | `tools/xrCompress/` — pack a folder (legacy flags) |
| `xrUnpack` | executable | `tools/xrUnpack/` — extract or `--list` an archive |

All of them: `cxx_std_20`, `-Wall -Wextra -Werror`, no unity build. The CLI
tools are developer-only and are not part of the install / package.

## Allowed Dependencies
- `xrDevTools` (`PUBLIC`): L0 `core` (`xrCore`, which carries the Tracy public
  headers), `vfs` (`xrVfs`), `math` (`xrMiscMath`); `xrImGui` (ImGui core);
  L1 `platform` **headers only** (`IWindow`, `IInput`, `InputCodes`) through the
  `INTERFACE` target `xrPlatformHeaders`.
- `xrDevToolsArchive` (`PRIVATE`): `xrCore` (crc32, LZ file table), `xrLzokay`
  (MIT `lzokay`, `Externals/lzokay`). Its public header is std-only.
- Forbidden: L2 peers (`render`, `audio`, `physics`, `scripting`,
  `ui_core`), L3 `xrEngine` (`Device`, `Console`, `pInput`, `GEnv`), L4
  `xrGame` / `xrServerEntities`, SDL (`xrPlatform` backend), `xrImGuiGL`,
  `${XRAY_SOURCE_DIR}/src` root includes. Every include is module-relative
  (`devtools/…`, `core/…`, `platform/…`).

## ImGui split (`Externals/imgui-proj`)
- `xrImGui` — ImGui core (context, widgets, tables, draw lists, docking,
  viewports). No GL, no platform backend. Linked by `devtools` and every
  other ImGui user.
- `xrImGuiSDLGPU` — `imgui_impl_sdlgpu3` on top of `xrImGui` (+ `SDL3`). Only
  `src/render/backend_sdl_gpu` (`xrRender_SDLGPU`) links it.
- The platform side of ImGui is `IDevTools` itself (over `IDevToolsHost`), so
  there is no `imgui_impl_sdl3` anywhere.

## Public Contract (`include/devtools/`)
- `IDevTools.hpp`: `IDevTools` + `CreateDevTools()`. `Initialize(host, desc)`
  / `Shutdown()`, `BeginFrame(DevFrameInfo)` → `DrawTools()` → `EndFrame()`,
  `GetState` / `SetState` / `SwitchToNextState` (Hidden → Full → Light if a
  tool is open, else Hidden → Hidden), `HandleInput(DevInputEvent)` (returns
  "consumed"), `OnAppActivate`, tool registry (`RegisterTool`,
  `UnregisterTool`, `FindTool`, `IsAnyToolOpen`), `GetDefaultWindowFlags()`,
  `GetTraceRing()`. `DevToolsDesc` (ini / log path, viewports, docking,
  debug checks), `DevInputEvent` (key / mouse / wheel / text / focus / window
  enter-leave, engine codes from `platform/InputCodes.hpp`).
- `IDevToolsHost.hpp`: what L3 provides — main window + input
  (`platform::IWindow` / `IInput`, may be null when headless), UTF-8 clipboard,
  `SupportsViewports()` + `GetDisplays()` + `CreateViewportWindow()`,
  `OnDevToolsStateChanged()` (mouse grab), `DrawFileMenuItems()`.
  `DevToolsState` + `DevToolsStateName()`.
- `DevPanels.hpp`: `DevTool` (legacy `xray::editor::ide_tool`, alias kept)
  with ini persistence hooks; `RendererPlayground`, `WeatherGatePanel`,
  `ALifeInspector`.
- `IRendererDebugHost.hpp`: frame stats, GL bindings, render targets,
  pipeline toggles, shader hot reload; `GLErrorRing` (thread-safe ring of the
  last 64 GL errors, `Snapshot()` oldest → newest).
- `IWeatherDebugSource.hpp`, `IALifeDebugDataSource.hpp`: plain-data sources
  implemented by L3 (rain / environment) and L4 (A-Life simulator).
- `DbgTrace.hpp`: `DBG_TRACE(category, fmt, …)` → Tracy message + installed
  `TraceRing` sink (`SetTraceSink`); `DBG_ZONE(name)` → Tracy zone.
- `ImGuiHelpers.hpp` (`xray::imgui`): `ScopeID`, `Selector`, `ItemHelp`,
  `MenuItemWithShortcut`, engine key → `ImGuiKey` / mouse / cursor maps.
- `BuildInfo.hpp`: see below.
- `devtools/tools/Archive.hpp` (`xrDevToolsArchive`, namespace
  `xray::devtools::archive`): `Writer`, `Pack(PackJob)`, `ScanFolder`,
  `Reader`, `Unpack`, `DiffFolders`, `CopyFiles`, name rules
  (`IsSafeEntryName`, `IsLegacySkipped`, `ShouldCompress`).

## BuildInfo (`XRAY_FORK_VERSION`, #183)
- Root cache variable `XRAY_FORK_VERSION` (default `1.6.02.dev`), passed to
  `xrDevTools` as the `XRAY_FORK_VERSION="…"` compile definition
  (`BuildInfo.cpp` fails to compile without it).
- `GetBuildVersionString()` = `FormatBuildVersion(GetForkVersion(),
  xrCore::GetBuildCommit(), Core.GetBuildId())`, e.g.
  `1.6.02.dev (a871103, build 10181)`; the sha part is dropped when the commit
  is not hex / shorter than 7, the build part when the id is 0.
- Shown in the right corner of the Full-state menu bar.

## xrCompress / xrUnpack
- Format (same as `vfs/LocatorAPI.cpp`): optional chunk 666 header ini, chunk 0
  payloads, chunk 1 (`| CompressMark`) LZ-packed file table; `size_real ==
  size_compr` means stored, otherwise LZO1X. Identical files share one payload.
- `xrCompress <folder> [-ltx f.ltx | -header f] [-xdb] [-fast] [-store]
  [-max_size MB] [-filename name]` → `<folder>.pack_#N` (or `.xdbN`); volumes
  split at 1900 MB. `xrCompress -diff <new> <old> -out <dir> [-nocrc]
  [-nobinary] [-nosize]` copies changed / new files.
- `xrUnpack <archive> <out_dir>` extracts (crc32 checked, absolute and `..`
  names refused); `xrUnpack --list <archive>` prints the file table.
- Legacy MSVC-only parts dropped: `GetCommandLine`, `CLocatorAPI`,
  `$target_folder$`; std::filesystem on Linux and macOS.

## Invariants & Ownership
- No singleton: L3 owns the `IDevTools` instance; a `DevTool` belongs to at
  most one service, moves on re-registration and unregisters itself in its
  destructor. `Shutdown()` keeps tools registered; the service destructor
  detaches them.
- Main thread only (ImGui). `GLErrorRing::Push` and `TraceRing::Push` are
  thread-safe; `DBG_TRACE` without a sink and without Tracy returns before
  formatting.
- Only the Full state consumes input; focus and window enter / leave are never
  consumed. Leaving Full releases text input, mouse capture, click-through and
  every held key / button, and resets the OS cursor shape to the arrow.
- `Shutdown()` destroys secondary viewport windows, clears the ImGui platform
  backend fields, restores the previous trace sink and saves the ini
  (`[OpenXRay][<tool>]` sections) while tools are still registered.
- Every `ImGuiViewport::PlatformHandle` is a `platform::IWindow*`; the L3
  renderer wires `ImGuiPlatformIO::Renderer_*` and the GL contexts.

## Verification
- Unit tests: `ctest -R devtools_service` (label `l2`, target `l2_tests`):
  lifecycle, state machine, input routing, clipboard, multi-viewport callbacks
  on mock windows, registry + ini round trip, panels on mock sources,
  `GLErrorRing` / `TraceRing`, `BuildInfo`, `Archive.hpp` pack / unpack / split /
  diff, entry-name (`max_entry_name`) and corrupt `size_real` limits, and the
  real `xrCompress` / `xrUnpack` executables on temp folders.
- Layering: `xr-dev graph devtools`, `xr-dev check`.
- Live: Full / Light toggle, viewports and the Weather Gate panel in the game
  (`xrEngine` `DevToolsHost` over `IDevTools`) on macOS (air15) and Linux.
