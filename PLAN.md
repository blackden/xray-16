# Modular X-Ray Engine — Architecture & Roadmap (v1.0 → v2.0)

Status: **Approved via `/grill-me` (2026-12-21)**
Primary Repository: `github.com/blackden/xray-16` (branch `main`, seeded from `OpenXRay/xray-16:dev` @ `2a8e51405`, preserving git history and OpenXRay/GSC attribution)
Legacy Archive (read-only reference): `git.fedorov.tech/ragnar/xray-16-legacy-gl` (renamed & archived from `ragnar/xray-16`)

---

## 1. Architectural Decisions (Fixed)

1. **Project Scope — Independent Modular Engine:** Deep architectural refactoring of X-Ray. We detach permanently from upstream `OpenXRay/xray-16` and build a clean, maintainable modular engine on its codebase.
2. **Platforms & PAL (`platform/`):**
   - Active targets: **macOS Apple Silicon (`arm64`)** and **Linux (`x86_64` / `arm64`)**, built on standard C++20/23 + `SDL3` + `OpenAL Soft`.
   - OS-specific code lives strictly behind a single Platform Abstraction Layer (`platform/macos/`, `platform/linux/`, `platform/null/`).
   - `platform/windows/` remains cleanly addable later (~500–1000 LOC over `SDL3`) without scattering `#ifdef WINDOWS`.
   - Removed permanently: legacy `Win32`/COM/`DirectX 9–11`, `Android`, `WebGL2`/Emscripten, `FreeBSD`/`OpenBSD`.
3. **Game Scope (`CoP-first`, Trilogy-ready):**
   - Version 1.0 targets **single-player S.T.A.L.K.E.R.: Call of Pripyat (CoP)** with 100% compatibility for vanilla assets (`.db`, `.ltx`, `.ogf`, `.ogg`, `.dds`, levels), Lua scripts, and `.scop` saves.
   - Core engine layers know nothing about the specific game; `vfs` and asset loaders keep clean format versioning so `game/cs` and `game/soc` can plug into a unified launcher later.
   - Removed permanently: scattered `if (ShadowOfChernobylMode)` / `if (ClearSkyMode)` branches in `xrGame`, external multiplayer (`GameSpy`, `xrGameSpy`, Deathmatch/ArtefactHunt/CTA modes, anti-cheat), and Win32 VCL `Editors` SDK. Internal local client–server A-Life loop is preserved.
4. **Two-Layer Modular Renderer:**
   - Removed permanently: `xrRender_R1`–`R4` and DirectX types/shaders.
   - Clean split into **`RenderFrontend`** (scene, visibility/HOM, lights, weather, particles — zero GPU API calls) and a strict **`IRenderBackend`** contract:
     - `backend/opengl` — cleaned OpenGL 4.1 backend for v1.0 (authentic CoP visuals, steady 60 FPS without throttling on M4 Air, works on macOS and Linux).
     - `backend/null` — headless stub for fast automated level/engine tests on `forge` (Linux) and CI without a GPU.
     - `backend/sdl_gpu` — planned for v2.0 (native Metal on macOS, Vulkan on Linux, DX12 on Windows via `SDL3` GPU API) with zero changes outside the backend module.
5. **5-Layer Modular Monolith (Strict Unidirectional DAG):**
   ```
   L4  game/cop           (CoP gameplay, A-Life, quests, UI — isolated behind EngineContext)
         ↓
   L3  engine             (main loop, event bus, EngineContext, 3-layer graceful shutdown + watchdog)
         ↓
   L2  audio | render | physics | scripting | devtools   (independent services; NO peer dependencies)
         ↓
   L1  platform           (macos / linux / null + SDL3 window/input)
         ↓
   L0  core | vfs         (memory, strings/CP1251-UTF8, math, logging, .ltx, versioned .db VFS)
   ```
   - **Levels 0–3:** Full clean redesign with explicit public `include/<module>/` contracts, private `src/`, `EngineContext` dependency injection (eliminating global `Device`/`Engine`/`Render`/`Sound` singletons), and unit tests.
   - **Level 4 (`game/cop`):** Strict outer boundary (zero direct `#include` into L0–L3 internals; all engine calls routed through `EngineContext`), stripped of MP/`SoC`/`CS` dead code. Deep internal refactoring of ~2000 gameplay/AI classes is deferred to post-1.0 so gameplay and Lua scripts stay authentic.
6. **Build & Linking Model — Static Modules, Single Binary:**
   - Every module is a CMake `STATIC` library enforcing `PUBLIC` vs `PRIVATE` header visibility at compile time.
   - Links into **one clean executable** (zero `XRCORE_API`/`XRENGINE_API` export macro noise, zero `@rpath`/`dlopen` fragility or 15-dylib signing pain inside macOS `.app` bundles).
7. **Quality Gates & Ratchet Discipline (Day 1):**
   - **Always-green rule:** Every stage/PR must keep Linux (`forge`) and macOS (`air15`) builds compiling, `CTest` passing, and CoP runnable on golden saves.
   - **Architecture ratchet:** Automated boundary-audit script tracks legacy `#include`/singleton exceptions; violations may only decrease toward zero, never increase.
   - **Formatting & Docs:** `.clang-format` enforced in CI; concise 1-page ADRs in `docs/adr/` replace the old 184k-line `notes/` dumps.
   - **Dual CI (GitHub Actions):** `ubuntu-latest` (L0–L3 + headless `CTest` + boundary ratchet + formatting) and `macos-latest` (`arm64` full build + `CTest` + `.app`/`.dmg` packaging).
8. **Legacy Features to Port Cleanly (from `ragnar/xray-16-legacy-gl`):**
   - `SoundRender_EffectsA_EFX` (EFX + HRTF on `openal-soft`, strip EAX)
   - `_GetItem` stack-overflow fix + `-fstack-protector-strong`
   - CP1251/UTF-8 unit test suite (CTest)
   - Missing Apple OpenGL fixes (`glHW.cpp`, `glr_screenshot.cpp`, `rgl_shaders.cpp`, `Rain.cpp`)
   - `GameDataResolver` (adapted from `tmlev/macos-app-bundle` for `~/Games/STALKER-CoP`)
   - 3-layer graceful shutdown + hang watchdog (without the old custom Cocoa window layer)
   - `DBG_TRACE`, `xrUnpack`, ImGui dev panels (`ALifeInspector`, `WeatherGatePanel`, `RendererPlayground`)
   - Compact `Makefile`, `.app` + All-in-One `.dmg` bundler, `install-cop-steamcmd.sh`
   - **Explicitly excluded:** 3,500-line custom Cocoa SDL2 replacement, 184k-line `notes/`, 8 `.claude/agents/` role files, GameSpy HTTP auto-updater.

---

## 2. Execution Roadmap

### Stage 0 — Repository Setup, Baseline & Quality Harness
- Rename and archive Gitea `ragnar/xray-16` → `ragnar/xray-16-legacy-gl` (read-only).
- Clone `github.com/blackden/xray-16` into `/home/claude/fedorov_tech/games/openxray`, create clean default branch `main` off `dev` (`2a8e51405`).
- Verify baseline green build on `forge` (Linux) and `air15` (macOS `arm64`, single clean build directory ~3–4 GB).
- Capture 5 golden CoP acceptance saves on `air15`:
  1. Zaton daytime exterior (water, foliage, sun shadows)
  2. Heavy rain / storm weather
  3. Night / underground dynamic lights & flashlight
  4. Active combat / particles / audio EFX
  5. Main menu, PDA, Russian input & save/load
- Land Day-1 quality harness: `.clang-format`, `docs/adr/0001..0004`, architecture boundary ratchet script, `CTest` wiring, and dual GitHub Actions workflow (`ubuntu-latest` + `macos-latest`).

### Stage 1 — The Great Pruning & Single-Binary Conversion
- Strip `Win32`/COM/`DirectX` (`R1`–`R4`), `Android`, `WebGL2`, `FreeBSD`, `Win32 SDK Editors`, external multiplayer (`GameSpy`, `xrGameSpy`, MP modes), and scattered `SoC`/`CS` branches in `xrGame` (preserving VFS/loader format versioning).
- Convert internal shared libraries to CMake `STATIC` modules linking into a single executable; strip `*_API` DLL export macros.
- **Exit gate:** Single binary compiles on Linux + macOS, golden CoP saves load and run on `air15`, ratchet baseline drops sharply.

### Stage 2 — Layer 0 (`core` + `vfs`) & Layer 1 (`platform` + SDL3)
- Isolate `core` and `vfs` with strict `include/` boundaries; port `_GetItem` fix, `-fstack-protector-strong`, CP1251/UTF-8 tests, `GameDataResolver`, and versioned `.db` archive readers.
- Create `platform/` (`macos/`, `linux/`, `null/`) and complete migration of windowing/input/lifecycle to **SDL3** (reference: `yohji/feat/framegraph` `xrCore`/`xrEngine` patterns, adapted for OpenGL context creation).
- Verify Retina scaling, fullscreen Spaces, mouse capture/bounds, Russian keyboard layout, and Backspace on `air15` (M4 + macOS 27.x).
- **Exit gate:** L0 and L1 compile and pass `CTest` standalone on `forge` (Linux) with zero upward includes; CoP runs cleanly on `air15` via SDL3.

### Stage 3 — Layer 2 Services & Layer 3 (`engine` / `EngineContext`)
- **`audio`:** Introduce `IAudio` + `OpenAL Soft` (`EFX + HRTF`, strip `EAX`) + `null` stub.
- **`render`:** Split `RenderFrontend` and `IRenderBackend`; land clean `backend/opengl` (with ported Apple GL fixes) and headless `backend/null` for `forge` tests.
- **`physics` & `scripting`:** Isolate `IPhysics` and `IScriptEngine` (LuaJIT) behind clean public headers with zero peer-service includes.
- **`devtools`:** Port `DBG_TRACE`, `xrUnpack`, and ImGui dev panels (`ALifeInspector`, `WeatherGatePanel`, `RendererPlayground`) cleanly without Cocoa hacks.
- **`engine`:** Introduce `EngineContext` replacing global `Device`/`Engine`/`Render`/`Sound` singletons across L0–L3, plus deterministic 3-layer graceful shutdown and hang watchdog.
- **Exit gate:** Zero forbidden cross-layer includes across L0–L3; headless smoke test (`backend/null` + `audio/null`) passes on `forge`; full game passes golden saves on `air15`.

### Stage 4 — Layer 4 (`game/cop`) Boundary, Packaging & v1.0 Acceptance
- Lock outer boundary of `game/cop`: zero direct `#include` into L0–L3 `src/`, all engine access through `EngineContext` and public headers. Architecture ratchet count for L0–L3 = `0`.
- Build packaging toolchain: compact `Makefile`, macOS `.app` bundle + All-in-One `.dmg`, `install-cop-steamcmd.sh`, automated GitHub Actions release build (`macos-latest` arm64 + `ubuntu-latest`).
- **v1.0 Definition of Done:**
  - Single static-module binary runs vanilla CoP cleanly on M4 Air (`air15`) and Linux (`forge` tests + client).
  - Steady 60 FPS on M4 Air without thermal throttling across all 5 golden saves.
  - Working EFX + HRTF audio, clean Retina/Spaces/mouse/Cyrillic/Backspace input, zero hang on exit.
  - Green dual CI (`ubuntu-latest` + `macos-latest`), zero boundary-ratchet regressions, CI `.app`/`.dmg` verified live on `air15`.

### Stage 5+ — Post-1.0 Roadmap (v2.0 Foundations Already in Place)
- `backend/sdl_gpu`: Native Metal (macOS) / Vulkan (Linux) / DX12 (Windows) backend behind `IRenderBackend`.
- `platform/windows/`: Windows support (~500–1000 LOC over `SDL3`).
- `game/cs` & `game/soc`: Clear Sky and Shadow of Chernobyl modules inside the unified launcher.
- Incremental internal refactoring of `game/cop` subsystems (UI → weapons → AI/A-Life) on top of the clean v1.0 engine.

---

## 3. Working Loop (`forge` ↔ `air15` ↔ GitHub Actions)

- **Design, coding, review & fast tests on `forge` (`/home/claude/fedorov_tech/games/openxray`):** Antigravity orchestrates architecture/inspections/acceptance; `claude-worker` implements C++/CMake changes and fresh-context diff reviews; Linux build + `CTest` + ratchet checks run locally in seconds.
- **Live macOS builds & golden-save verification on `air15`:** One clean incremental build directory (~3–4 GB, no duplicate clones), tested against `~/Games/STALKER-CoP` (`xrussian.db`).
- **CI & Releases on GitHub (`blackden/xray-16`):** Automated verification on every push and clean `.app`/`.dmg` artifacts for distribution.
