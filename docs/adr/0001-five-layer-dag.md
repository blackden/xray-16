# ADR-0001: Five-Layer Unidirectional Engine DAG

- **Status:** Accepted
- **Date:** 2026-12-21

## Context
Legacy `OpenXRay` modules exhibit pervasive circular and upward dependencies (`xrCDB -> xrAPI/imgui`, `xrSound -> xrEngine`, `xrParticles -> xrEngine`, `xrUICore -> xrEngine/xrSound/xrScriptEngine`), broad `${XRAY_SOURCE_DIR}/src` root include exposure, and global singletons (`GEnv`, `Device`, `Engine`, `Render`, `Sound`). This blocks isolated unit testing, headless Linux execution, and incremental subsystem replacement.

## Decision
Reorganize the codebase into a strict 5-layer unidirectional Directed Acyclic Graph (DAG):

```
L4  game/cop           (CoP gameplay, A-Life, quests, UI — locked behind EngineContext)
      ↓
L3  engine             (main loop, event bus, EngineContext, 3-layer shutdown + watchdog)
      ↓
L2  audio | render | physics | scripting | ui_core | devtools   (independent peers; zero peer includes)
      ↓
L1  platform           (macos / linux / null + SDL3 window/input)
      ↓
L0  core | vfs | math | cdb | materials   (pure foundation; zero upward dependencies)
```

- **L0–L3** receive clean public `include/<module>/` contracts, private `src/`, constructor dependency injection via `EngineContext` (`Bridge -> Drain -> Delete` migration), `-Wall -Wextra -Werror`, and standalone `CTest` targets.
- **L4 (`game/cop`)** locks its outer boundary to `EngineContext` and public L0–L3 headers, with deep internal refactoring of ~2,000 gameplay/AI classes deferred to post-1.0 (`M5.D`) to preserve vanilla CoP and `.scop` save compatibility.

## Consequences
- **Gains:** L0–L3 compile and test standalone on headless Linux (`forge` + CI) with `ASan`/`UBSan`, peer L2 services can be swapped independently (e.g., `null` backends for CI), and architectural drift is caught mechanically.
- **Trade-offs:** Refactoring `GEnv` and severing `xrCDB`/`xrSound`/`xrUICore` cycles requires staged `Bridge -> Drain -> Delete` effort across M2–M4; deep `game/cop` cleanup is deferred until after v1.0.
- **6-Month Maintenance Cost:** Low — `xr-dev check` and `xr-dev graph` enforce layer boundaries and root-include removal automatically on every PR.
