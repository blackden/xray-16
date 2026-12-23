# Module: engine (Layer L3)

## Purpose
Engine orchestration: application startup/shutdown (`CApplication`), main
loop, event bus (`CEventAPI`), renderer/game module selection (`CEngineAPI`),
scheduler, and the service table `EngineContext` that L3/L4 code reads instead
of the legacy `GEnv` (`xrAPI.h`). Today the CMake target is `xrEngine`
(`src/xrEngine/`); it moves to `src/engine/` later in M3.

M3.1 (#33) lands step 1 `Bridge` of ROADMAP §3.3 `Bridge → Drain → Delete`:
`EngineContext` exists and mirrors `GEnv`; owners do not move yet. The full
singleton drain and the 3-layer shutdown + watchdog land in M3.7 (#39).

## Allowed Dependencies
- Lower layers: L0 `core`, `math`, `cdb`, `vfs`, `materials`; L1 `platform`
  (`PUBLIC xrPlatform`); L2 legacy services through `PRIVATE` links
  (`xrSound`, `xrScriptEngine`, `xrImGui`, `xrAPI`).
- External libraries: `SDL3::SDL3` (`PUBLIC` until M3 moves events behind
  `platform`), OpenAL, Ogg, Theora.
- Forbidden: L4 headers (`xrGame`, game-specific types). `EngineContext.hpp`
  holds forward declarations only: no SDL, GL or L2 implementation headers.

## Public Contract
- `EngineContext.hpp`: `xray::engine::EngineContext` — plain struct of
  non-owning pointers:
  - L1: `platform`, `main_window`, `input`;
  - L2: `sound`, `render`, `render_factory`, `debug_render`, `draw_utils`,
    `ui_render`, `physics` (M3.5), `script_engine`, `ui`, `devtools` (M3.6);
  - L3: `sound_manager` (`CEngine::Sound`), `events` (`CEngine::Event`),
    `console`.
  - Scoped legacy reads: `SyncRenderFromLegacy()` (`Render`, `RenderFactory`,
    `DRender`, `DU`, `UIRender`), `SyncSoundFromLegacy()` (`Sound`),
    `SyncGameFromLegacy()` (`ScriptEngine`, `UI`).
  - Clears: `ClearRender()`, `ClearGame()`, `ClearSound()`,
    `ClearServices()` (all L2/L3), `Clear()` (everything).
- `Engine.h`: `CEngine::GetContext()` — the single context instance, owned by
  the global `Engine`.
- `EngineAPI.h`: `CEngineAPI::BindContext(EngineContext*)` — set by
  `CEngine::Initialize()` before renderer selection.

## Bridge contract (M3.1)
Legacy owners still write `GEnv`. The context copies each group of fields
only after its writer is done, always on the main thread:

| group | written by | synced at | cleared at |
|-------|------------|-----------|------------|
| render | renderer `SetupEnv()` | `CEngineAPI::SelectRenderer()` → `SyncRenderFromLegacy()` | `CEngineAPI::Destroy()` → `ClearRender()` |
| sound | `CSoundManager::CreateDevicesList()` (worker task) | `CApplication` after `Wait(createSoundDevicesList)` → `SyncSoundFromLegacy()` | before `Engine.Sound.Destroy()` → `ClearSound()` |
| game | `IGame_Persistent::OnAppStart()` | `CApplication` after `OnAppStart()` → `SyncGameFromLegacy()` | before `OnAppEnd()` / `destroy_persistent()` → `ClearGame()` |
| platform | `CApplication` | set directly after platform init | `Clear()` before `IPlatform::Shutdown()` |
| window | `CRenderDevice::Initialize()` | set directly | before `Device.Destroy()` |
| console, events, sound facade | `CApplication` | set directly | `console` before `destroyConsole()`; rest in `CEngine::Destroy()` |

Rules:
- No blanket sync. A helper reads only its own fields, so reading render
  services never races the sound task that writes `GEnv.Sound`.
- A pointer is cleared before its owner dies, never re-read from `GEnv`
  during teardown (renderer `ClearEnv()` is not called on shutdown).
- `script_engine` may lag `GEnv.ScriptEngine`: the game AI space creates it
  lazily. L3 code must null-check it until the Drain step.
- The context never publishes back into `GEnv`; the Drain step (M3.7 #39)
  inverts the direction (owners write the context, legacy reads a mirror).

## Invariants & Ownership
- Every pointer is non-owning. Owners: `CApplication` (platform),
  `CRenderDevice` (main window), renderer module (render services),
  `CSoundManager` (sound core), game module (script engine, UI core),
  `CEngine` (events, sound facade, the context itself).
- Main-thread only: no sync or clear call runs while a task that writes the
  same `GEnv` field may still be in flight.
- Shutdown order (`~CApplication`): `ClearGame` → game persistent end →
  console → `ClearSound` → sound destroy → window → `CEngine::Destroy()`
  (`ClearRender`, `ClearServices`) → `Core._destroy()` → `Clear()` →
  platform shutdown.

## Verification
- Build: `xr-dev build linux-headless-debug --target xrEngine --jobs 2 --errors-only`
- Tests: `xr-dev test --headless` (L0/L1 suites; no L3 ctest yet — the
  context contract is covered by review and the live run until M3.7).
- Graph: `xr-dev graph --cycles`, `xr-dev graph --scope-check origin/main`.
- Live oracle: `xr-dev mac verify` (startup, main menu, quit) on air15.
