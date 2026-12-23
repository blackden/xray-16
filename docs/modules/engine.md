# Module: engine (Layer L3)

## Purpose
Engine orchestration: application startup/shutdown (`CApplication`), main
loop, event bus (`CEventAPI`), renderer/game selection (`CEngineAPI`),
scheduler, console, and `EngineContext`/`EngineRuntime` — the non-owning
service table and runtime accessor replacing legacy `GEnv`/`Device`/`Engine`/
`pInput`/`Console`/`g_pGameLevel` across L0–L3. Lives in `src/engine/`
(`xrEngine`) and `src/engine/net/` (`xrNetServer`, in-process loopback) since
M3.7 (#39), compiled as C++20 `-Wall -Wextra -Werror` with zero root `src/`
includes.

## Targets
- `xrEngine` (`src/engine/`): `STATIC`, `PUBLIC` `src/engine/include` +
  `src/render/include` (legacy `Include/xrRender`), `PRIVATE` `src/engine/src`
  + `Externals/imgui`.
- `xrNetServer` (`src/engine/net/`): `STATIC`, `PUBLIC` `src/engine/include`
  (`xrNetServer/*`), `PRIVATE` `src/engine/net/src`.
- `xr_3da` (`src/xr_3da/`): executable entry point (`entry_point.cpp`), links
  `xrEngine`, `xrRender_GL`, `xrRenderNull`, `xrGame`; no root `src/` include.

## Allowed Dependencies
- Lower layers: L0 `xrCore`, `xrVfs`, `xrMiscMath`, `xrCDB`, `xrMaterialSystem`;
  L1 `xrPlatform` (`PUBLIC`); L2 `xrSound`, `xrUICore` (`PUBLIC` for legacy
  headers), `xrPhysics`, `xrRenderFrontend`, `xrScriptEngine`, `xrDevTools` (`PRIVATE`).
- External libraries: `SDL3::SDL3`, `xrImGui` (`PRIVATE`), OpenAL, Ogg, Theora.
- Forbidden: L4 headers (`xrGame`, `xrAICore`, `xrServerEntities`), `xrAPI`/
  `GEnv` or any L0–L3 global singletons, and L3 → `xr_3da` private headers.
  `EngineContext.hpp` holds forward declarations only.

## Public Contract (`src/engine/include/`)
- `xrEngine/EngineContext.hpp`: `xray::engine::EngineContext` — non-owning
  service table (L1 `platform`/`main_window`/`input`, L2 `audio`/`sound`/
  `render*`/`physics`/`script_engine`/`ui`/`devtools`, L3 `render_frontend`/
  `events`/`console`/`engine`/`device`/`engine_input`/`game_level`) plus
  `on_changed` + `NotifyChanged()` for L4's legacy mirror and scoped clears
  (`ClearRender()`, `ClearGame()`, `ClearSound()`, `ClearServices()`, `Clear()`).
- `xrEngine/EngineRuntime.hpp`: `BindRuntime()` (`CApplication` only),
  `TryRuntime()`, `Runtime()`, `GetEngine()`, `GetDevice()`, `GetConsole()`,
  `GetInput()`, `GetGameLevel()`, `SetGameLevel()`.
- `xrEngine/GameModule.hpp`: `GameModule` interface (`initialize(context, ...)`,
  `finalize()`, `create_persistent()`, `destroy_persistent()`) +
  `xray_get_game_module()` (defined by L4 `src/xrGame/xrGame.cpp`).
- `xrEngine/*.h`, `xrNetServer/*.h`: transitional L3/L4 headers under
  `src/engine/include/` until M4.1.

## Invariants & Ownership
- Zero L0–L3 singletons: `CApplication` owns `m_context` (first), `m_platform`,
  `m_device`, `m_engine`, `m_console`, `m_input`, and binds `EngineRuntime` for
  its full lifetime. L4 mirrors legacy names (`Device`, `Engine`, `GEnv`,
  `pInput`, `Console`, `g_pGameLevel`) in `xrServerEntities/legacy/EngineGlobals.hpp`
  and `xrGame/legacy_globals.cpp` via `on_changed`.
- 3-layer deterministic shutdown (`~CApplication`):
  1. **L4 game**: `OnAppEnd()` → `destroy_persistent()` → `ClearGame()`.
  2. **L3 engine & L2 services**: drop `engine_input`, `destroySettings()`,
     `LALib.OnDestroy()`, `DestroyConsole()`, `DestroyDevTools()`, `ClearSound()`
     + `Sound.Destroy()`, `device.Destroy()`, `engine.Destroy()` (finalizes
     `GameModule`, clears render/services), reset `m_engine`/`m_device`.
  3. **L1 platform & L0 core**: `context.Clear()` → `m_platform->Shutdown()` →
     `Core._destroy()` → `BindRuntime(nullptr)` → `xrDebug::Finalize()`.
- Main-thread hang watchdog (`xrDebug::StartWatchdog`, POSIX): configured from
  `dev_watchdog_seconds` or `-watchdog <sec>` (0 = off); `xrDebug::Heartbeat()`
  runs each frame and between shutdown phases. On stall: logs to stderr, sends
  `SIGUSR1` (`sa_flags = 0` to interrupt blocking syscalls), then `_exit(128 + SIGKILL)`
  after grace period.
- Headless boot (`-platform null` / `-headless` / `-dedicated`): requires
  `-nogame` (`CApplication::SelectPlatform`), uses `xrRenderNull` + `audio::Null`,
  skips splash/window/GL/game, and supports `-max_frames <N>` for clean exit.

## Verification
- Build: `xr-dev build linux-headless-debug --target xrEngine --jobs 2 --errors-only`
- Checks: `xr-dev check`, `xr-dev graph engine`, `xr-dev graph --cycles`,
  `xr-dev graph --scope-check origin/main`
- Live / headless smoke: `xr_3da -platform null -nogame -max_frames 5` and
  `xr-dev air15` / `xr-dev mac` golden runs.
