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
  `events`/`console`/`engine`/`device`/`engine_input`/`game_level`) and scoped
  clears (`ClearRender()`, `ClearGame()`, `ClearSound()`, `ClearServices()`,
  `Clear()`).
- `xrEngine/EngineRuntime.hpp`: `BindRuntime()` (`CApplication` only),
  `TryRuntime()`, `Runtime()`, `GetEngine()`, `GetDevice()`, `GetConsole()`,
  `GetInput()`, `GetGameLevel()`, `SetGameLevel()`.
- `xrEngine/GameModule.hpp`: `GameModule` interface (`initialize(context, ...)`,
  `finalize()`, `create_persistent()`, `destroy_persistent()`) +
  `xray_get_game_module()` (defined by L4 `src/xrGame/xrGame.cpp`).
- `xrEngine/LoadStats.hpp`: `LoadPhaseKind`, `LoadStatsSnapshot`,
  `FormatLoadStatsLine()`, `LoadDrawThrottle` (`33 ms` / ~30 Hz with guaranteed
  initial + final `100%` frame), and `ScopedLoadPhaseTimer` (for `Spawn`,
  subtracts nested `load_draw_ms` and `lua_ms` deltas).
- `xrEngine/SdlEventStorm.hpp`: `SdlEventStorm` (500 Hz synthetic SDL3 storm
  + `-qa_event_storm` / `Quiesce()` / `Shared()`), `InputProcessStats` (`i_Process`).
- `xrEngine/*.h`, `xrNetServer/*.h`: transitional L3/L4 headers under
  `src/engine/include/` until M4.1.

## Invariants & Ownership
- Zero singletons across L0–L4 (`xrAPI`/`GEnv` deleted in M4.1 #50):
  `CApplication` owns `m_context` (first), `m_platform`, `m_device`, `m_engine`,
  `m_console`, `m_input`, and binds `EngineRuntime` for its full lifetime. L4
  (`xrGame`, `xrServerEntities`, `xrAICore`) reads `EngineContext` directly via
  `EngineRuntime.hpp` (`Runtime()`, `GetDevice()`, `GetEngine()`, `GetConsole()`,
  `GetInput()`, `GetGameLevel()`).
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
- 3-phase frame pipeline (`mt_job_system`, default `1`, #136) & concurrency guards:
  1. Phase-1A read-only jobs (`AddPhase1ReadJob`, guarded by `m_phase1_read_lock`)
     queued during `CSheduler::Update()` are flushed by `FlushPhase1ReadJobs()`
     (swaps `seqPhase1Read` under `m_phase1_read_lock`, releases before execution)
     before Phase-2 `CLevel::OnFrame()`.
  2. Phase-1B read-only jobs queued during `seqFrame.Process()` are flushed before
     `stats.EngineTotal.End()`, `OnCameraUpdated()`, and `DoRender()`.
  3. Phase-3 (`ProcessFrame()`): swaps `seqParallel` into a local batch under
     `m_seq_parallel_lock` (`AddSeqParallel`, `HasSeqParallel`, `remove_from_seq_parallel`,
     which locks `m_seq_parallel_lock` and `m_phase1_read_lock` separately; `Destroy()`
     clears both under their locks) before running `seqParallel` + `seqFrameMT`
     concurrently with `DoRender()` when `mt_job_system=1` (or serially when `0`).
  `CRenderDevice::GetFramePhase()` tracks atomic `FramePhase` transitions
  (`Idle`/`Phase1Read`/`Phase2Main`/`Phase3Parallel`). `CApplication::ShowSplash()`
  blits directly on the main thread (no splash worker thread). `CEventAPI::OnFrame()`
  swaps `Events_Deferred` into a local batch while keeping remaining entries visible
  to `Peek()` so re-entrant `Defer()` never invalidates the iterated vector; `Dump()`
  locks `CS`. `IGame_Persistent` uses atomic `ll_dwReference` and `m_particles_lock`
  (`ps_register`/`ps_unregister`/`ps_schedule_destroy`/`ps_schedule_play`).
  `CObjectList::Update` parallelizes `PostUpdateCL` (`>= 256` items),
  `CEffect_Rain::OnFrame` uses per-probe `collide::ray_cache` slots, and
  `CCF_Skeleton::_RayQuery` uses `std::shared_mutex`. Lua exposes
  `engine_total_ms()` and `render_total_ms()` on `render_device`.
- Native UTF-8 text gateway & TrueType vector font atlas (#144): `StringTable`
  and `line_edit_control` keep UTF-8 forward (using `NormalizeToUtf8()` and
  UTF-8 boundary helpers). `CStringTable::Init()` parses language XMLs in
  parallel into per-file buffers and merges deterministically in lexicographical
  order with `openxray.xml` always last so bundled overlays win over base tables;
  on `XR_PLATFORM_APPLE`, all 4 `CStringTable` lookup methods (`translate`,
  `translate(..., fallback)`, `translate(..., out)`, `has_translation`) resolve
  `ui_mm_quit2windows` / `ui_mm_quit_windows_message` to `ui_mm_quit2macos` /
  `ui_mm_quit_macos_message` via `ResolvePlatformStringId()` with fallback to
  the original ID when absent. `CGameFont` bakes bundled TrueType fonts from
  `$game_fonts$` (`openxray_{sans,sans_medium,display_bold,mono}.ttf`, registered
  by `LocatorAPI::mount_fonts_overlay()`) via `imstb_truetype` into dynamic
  `R8_UNORM` atlases (`IFontRender::InitializeDynamicAtlas` /
  `UploadDynamicAtlas`, console `ui_vector_fonts`, default `1`, and
  `ui_font_scale`, default `1.0`, range `0.75..2.0`, gently dampening `>25px`
  titles), decoding via `DecodeUtf8OrCp1251ToWide` with legacy `.dds` fallback.
- Level-load telemetry, warm retention & memory budget (#173, PR-4.5A):
  `IGame_Persistent::OnAppStart()` configures `CDB::LevelModelCache` (`0 B` /
  `256 MiB`) and `IRender::SetMemoryBudgetBytes` (`0 B` / `1536 MiB`) from
  `ClassifyMemoryBudgetTier(QueryPhysicalMemoryBytes())`. `~IGame_Level()`
  clears `Sound->set_geometry_occ(nullptr, ...)` before `ObjectSpace` drops
  or evicts `shared_ptr<CDB::MODEL>`. `CRenderDevice::Destroy()`,
  `IGame_Persistent::OnGameEnd()`, and `KERNEL:quit` clear retained caches
  before `Resources->OnDeviceDestroy()`. `[LOAD_STATS]` logs phase timings
  guarded by `m_has_level_load_work`, throttled via `LoadDrawThrottle` (~30 Hz).
- Nanosecond frame pacer & GC slack (PR-4.5B): `ProcessFrame()` paces with
  `steady_clock` + `SDL_DelayPrecise()`, throttles minimized/occluded real
  windows at `5 Hz` via `<= 25 ms` event-pumping slices (skipping `DoRender()`
  only when `dwPrecacheFrame == 0`, excluded for `-platform null`/`-qa*`/`-golden`),
  and exposes `GetFrameSlackNs()` from previous frame work vs effective period
  for `CLevel::script_gc()`. `PreCache` defaults to `2` frames (`g_precache_frames`)
  and preserves the loaded camera basis in `CRenderDevice::OnCameraUpdated()`.
- SDL3 event hygiene & gamepad parity (`v1.2.2` / Wave C): `DrainWindowAndDisplayEvents()`
  drains `DISPLAY_*`/`WINDOW_*` in bounded batches (preserving last activation);
  `DrainUnhandledSdlEvents()` drains unhandled SDL3 events without touching
  `QUIT`/`TERMINATING`/`DISPLAY_*`/`WINDOW_*`/`GAMEPAD_ADDED..REMAPPED`;
  `CInput` drains up to 64 batches, safely ignores unknown `GAMEPAD_REMOVED`,
  tracks `InputProcessStats`, and defaults `psControllerStickSensY` to `0.16f`.

## Verification
- Build: `xr-dev build linux-headless-debug --target xrEngine --jobs 2 --errors-only`
- Checks: `xr-dev check`, `xr-dev graph engine`, `xr-dev graph --cycles`,
  `xr-dev graph --scope-check origin/main`
- Live / headless smoke: `xr_3da -platform null -nogame -max_frames 5` and
  `xr-dev air15` / `xr-dev mac` golden runs.
