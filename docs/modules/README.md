# Module Passports (`docs/modules/`)

Every L0–L4 engine module has one authoritative **Module Passport** (`docs/modules/<module>.md`, strictly `<= 150` lines) created or updated in the **same PR** that isolates or changes its public contract.

See [`_template.md`](./_template.md) for the required structure and [`WORKFLOW.md`](../../WORKFLOW.md) §6 for the documentation budget.

## Target Module Index

### Layer 0 — Foundation (zero upward dependencies)
- [`core`](./core.md) (`src/core/`) — memory, strings/CP1251–UTF-8, logging & rotation *(isolated M2.2)*
- [`vfs`](./vfs.md) (`src/vfs/`) — `LocatorAPI`, `.db` archives, `.ltx` config, `GameDataResolver` *(isolated M2.2)*
- `math` (`src/math/`) — vector/matrix math, `sse2neon` / SSE *(planned M2.1)*
- [`cdb`](./cdb.md) (`src/cdb/`) — OPCODE spatial queries & raycasts *(isolated M2.1)*
- `materials` (`src/materials/`) — `gamemtl.xr` data reader *(planned M2.1)*

### Layer 1 — Platform Abstraction (L0 + SDL3 only)
- [`platform`](./platform.md) (`src/platform/`) — `IPlatform`/`IWindow`/`IInput`; `macos/`, `linux/` (SDL3), `null/` *(isolated M2.4)*

### Layer 2 — Independent Services (L0 only; zero peer includes)
- [`audio`](./audio.md) (`src/audio/`) — `IAudio`, OpenAL Soft (`EFX + HRTF`), `Null` backend *(isolated M3.2)*
- [`render`](./render.md) (`src/render/`) — `RenderFrontend` + `IRenderBackend` (`opengl`, `null`, future `sdl_gpu`), `xrParticles` *(split M3.3; `sdl_gpu` planned M3.4)*
- [`physics`](./physics.md) (`src/physics/`) — `IPhysics` over `Externals/ode`, host contracts implemented by L3 *(isolated M3.5)*
- [`scripting`](./scripting.md) (`src/scripting/`) — `IScriptEngine` over `LuaJIT`/`luabind` *(isolated M3.5)*
- [`ui_core`](./ui_core.md) (`src/ui_core/`) — `IUICore` + injected `UIContext` services, UI widgets & HiDPI `ui_scale` *(isolated M3.5)*
- [`devtools`](./devtools.md) (`src/devtools/`) — `IDevTools` ImGui service (`xrImGui` core, no GL), panels, `DBG_TRACE`/Tracy, `BuildInfo`, `xrCompress`/`xrUnpack` *(isolated M3.6)*

### Layer 3 — Engine Orchestration
- [`engine`](./engine.md) (`src/xrEngine/` → `src/engine/`) — main loop, event bus, `EngineContext`, 3-layer shutdown + watchdog *(bridge M3.1; drain + shutdown planned M3.7)*

### Layer 4 — Game Logic
- `game/cop` (`src/game/cop/`) — CoP gameplay, A-Life, quests, UI behind `EngineContext` *(planned M4.1)*
