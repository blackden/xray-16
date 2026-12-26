# Modular X-Ray Engine — Engineering Roadmap (M0 → M5)

**Companion to:** `PLAN.md` (Architecture Blueprint), `WORKFLOW.md` (Operating Standard), `TOOLING.md` (`xr-dev` Agent Rails)
**Primary Repo:** `github.com/blackden/xray-16` (`main` off `OpenXRay/xray-16:dev` @ `2a8e51405`)
**Legacy Reference (read-only):** `git.fedorov.tech/ragnar/xray-16-legacy-gl`
**Active Workstations:** `forge` (Linux x86_64 — orchestration, coding, fast headless/Linux builds & tests) + `air15` (Apple M4 16/256, macOS 27.x — live builds, golden saves, thermal/FPS verification) + GitHub Actions (`ubuntu-latest` + `macos-latest` arm64)

---

## 1. Critical Path & Milestone Overview

| Milestone | Theme | Primary Target | Est. Effort (Focused Sessions) | Exit Gate |
|---|---|---|---|---|
| **M0** | Environment, Repos, Baseline & Quality Harness | `forge` + `air15` + CI | 2–3 sessions | Dual green baseline build, 5 golden CoP saves, `CMakePresets.json`, `xr-dev check`, dual GitHub Actions live |
| **M1** | The Great Pruning & Single-Binary Conversion | Repo-wide (`-40%` LOC) | 4–6 sessions | Zero Win32/DX/Android/WebGL/FreeBSD/GameSpy/SDK/`SoC`/`CS` branches; single `STATIC` executable runs CoP on `air15` |
| **M2** | Layer 0 (`core`/`vfs`/`math`/`cdb`/`materials`) & Layer 1 (`platform` + SDL3) | L0 + L1 | 6–9 sessions | L0–L1 compile & pass `CTest` standalone on `forge` with root `src/` include removed; SDL3 passes Retina/Spaces/mouse/RU input on `air15` |
| **M3** | Layer 2 Services (`audio`, `render`, `physics`, `scripting`, `ui_core`, `devtools`) & Layer 3 (`engine` / `EngineContext`) | L2 + L3 | 10–15 sessions | Zero cross-layer violations in L0–L3; `RenderFrontend + IRenderBackend` (`opengl` + `null`); EFX+HRTF; deterministic shutdown + watchdog; headless level smoke test on `forge` |
| **M4** | Layer 4 (`game/cop`) Boundary Lock, Packaging & v1.0 Release | L4 + Release | 4–6 sessions | L0–L3 ratchet count = `0`; `game/cop` calls engine only via `EngineContext`; soak save/load green; CI `.app`/`.dmg` accepted on 5 golden saves on M4 Air at steady 60 FPS |
| **M5+** | Post-1.0 Expansion (v2.0 Foundations) | `M5.A` (`sdl_gpu`, done), `M5.QA-2`, `M5.E` Multicore, `M5.F` Jolt, `M5.D` A-Life/formats, `M5.B/C` Win & Trilogy | Ongoing | Mechanical QA gates green; single-core CPU cap removed; modular Jolt physics; modernized `game/cop` & open formats; Windows + CS/SoC |

**Hard Invariant Across M0–M4:** Every merged slice keeps the `main` branch compiling on both Linux (`forge`) and macOS (`air15`), `CTest` green, `xr-dev check` non-increasing, and CoP playable on golden saves.

---

## 2. Complete Codebase Mapping (Legacy X-Ray → Target 5-Layer Architecture)

Every existing directory in `src/`, `src/utils/`, and `Externals/` is accounted for below so no orphan code survives the refactor.

### 2.1 `src/` Subsystems

| Legacy Path | Target Layer & Module | Action & Key Parasitic Dependencies to Break |
|---|---|---|
| `src/xrCore`, `src/xrCommon`, `src/Common` | **L0: `core`** + **L0: `vfs`** | Split `vfs` (`LocatorAPI`, `.db` versioned readers, `GameDataResolver`) out of `xrCore`. Port `_GetItem` fix, `-fstack-protector-strong`, CP1251/UTF-8 tests, log rotation (`#209`), `cfg_save` guard (`#47`). Remove root `src/` include. |
| `src/utils/xrMiscMath` + `xrCore/Math` | **L0: `math`** | Merge into a pure header/static math module (`sse2neon` on `arm64`, SSE on `x86_64`). Zero engine dependencies. |
| `src/xrCDB` | **L0: `cdb`** | **Break bug:** currently links `xrAPI` (`GEnv`) and includes `Externals/imgui`! Strip both so spatial queries & OPCODE raycasts live purely in L0. |
| `src/xrMaterialSystem` | **L0: `materials`** | Currently 3 files linking `xrAPI`. Remove `xrAPI` dependency; expose pure `gamemtl.xr` data reader in L0. |
| *(new)* | **L1: `platform`** | `platform/macos/`, `platform/linux/`, `platform/null/` + `SDL3` window, input, Retina/Spaces, refresh-rate picker (`#221`), `IsMainWindowEvent()` (`#220`), crash/signal hooks. |
| `src/xrSound` | **L2: `audio`** | **Break bug:** currently includes `src/xrEngine` directly and links `xrAPI`! Replace with `IAudio` + `OpenAL Soft` (`EFX + HRTF`, strip EAX) + `audio/null` + capability indicator (`#169`). |
| `src/Layers/xrRender`, `xrRenderGL`, `xrRenderPC_GL`, `xrRender_R2` *(shared deferred files)* + `src/utils/xrLC_Light/R_light.h` | **L2: `render`** | Split into `RenderFrontend` (scene/HOM/lights/weather — zero GL calls) + `IRenderBackend` (`backend/opengl` + `backend/null` + future `backend/sdl_gpu`). Absorb the `xrRender_R2` deferred pipeline files and `R_light.h` compiled by `xrRender_GL` during `M3.3` before removing legacy folders. Fix shader gamma (`#214`), GL error cascades (`#194`, `#46`), wake-from-sleep (`#168`), interior rain (`#36`). |
| `src/xrParticles` | **L2: `render` (or `particles`)** | **Break bug:** currently links `xrEngine`! Sever upward link so particles depend only on L0 (`core`/`math`/`vfs`). |
| `src/xrPhysics` | **L2: `physics`** | Isolate `IPhysics` over `Externals/ode`; depend strictly on L0 (`core`/`math`/`cdb`/`materials`), removing `xrAPI`/`xrEngine` leaks. |
| `src/xrScriptEngine` | **L2: `scripting`** | Isolate `IScriptEngine` over `LuaJIT`/`luabind`/`xrLuaFix`; remove `xrAPI` link. |
| `src/xrUICore` | **L2: `ui_core`** | **Break bug:** currently links `xrEngine` + `xrSound` + `xrScriptEngine` + `xrImGui` + `xrAPI`! Pass `IRender`/`IAudio`/`IInput` via interfaces; add Retina HiDPI `UI scale factor` (`#101`). |
| *(new)* + `src/utils/xrCompress` | **L2: `devtools`** | `DBG_TRACE`, ImGui dev panels (`ALifeInspector`, `WeatherGatePanel`, `RendererPlayground`), `Tracy` hooks, CLI tools `xrUnpack` & `xrCompress` (`#29`). |
| `src/xrEngine`, `src/xr_3da`, `src/Layers/xrAPI`, `src/xrNetServer/empty` | **L3: `engine`** | Unify main loop, event bus, `EngineContext` (absorbing & deleting `GEnv`/`xrAPI`), thin in-memory `loopback` (replacing `xrNetServer`, fixing 7s `net_Stop` `#56`), 3-layer graceful shutdown + `SIGUSR1` watchdog (`#63`/`#75`), build version string in main menu (`#183`). |
| `src/xrGame`, `src/xrServerEntities`, `src/xrAICore` | **L4: `game/cop`** | Strip MP modes (`game_sv_deathmatch`/`tdm`/`ah`/`cta`, `battleye`, `dedicated`), strip scattered `SoC`/`CS` branches, lock outer boundary to `EngineContext` + public L0–L3 headers. Fix bloodsucker water splash (`#40`) during acceptance. |
| `src/Layers/xrRenderDX11`, `xrRenderPC_R4` | **DELETE (M1)** | Dead DirectX renderers. *(Keep `src/Layers/xrRender_R2` until `M3.3` — `xrRender_GL` directly compiles ~30 deferred `.cpp` files from `../xrRender_R2/`.)* |
| `src/xrGameSpy` | **DELETE (M1)** | Dead external multiplayer / DNS stall (`#119`). |
| `src/editors`, `src/Include/editor`, `src/dummy`, `src/utils/mp_*`, `src/utils/xrLC_Light` *(except `R_light.h` until `M3.3`)* | **DELETE (M1)** | Win32 VCL editors & multiplayer utilities. Preserve `src/utils/xrLC_Light/R_light.h` (included by `xrRender_GL`) or relocate it into `xrRender` before deleting `xrLC_Light`. |
| `src/*.sln`, `src/*.vcxproj*`, `src/*.props`, `src/*.cdproj`, `appveyor.yml`, `ArchLinux/`, `debian/` | **DELETE (M1)** | Legacy Windows/distro build clutter. |

### 2.2 `Externals/` Subsystems

| External | Action | Notes |
|---|---|---|
| `LuaJIT`, `luabind`, `xrLuaFix` | **KEEP (L2 `scripting`)** | Core CoP script compatibility. |
| `ode`, `OPCODE` | **KEEP (L2 `physics` / L0 `cdb`)** | Strip `.vcxproj` files. |
| `gli`, `imgui`, `sse2neon`, `tracy`, `renderdoc` | **KEEP** | `sse2neon` essential for Apple Silicon `arm64`; `tracy` optional profiler for M4 thermal/FPS tuning. |
| `SDL3` *(new)* | **ADD (pinned version)** | `find_package(SDL3 QUIET)` with pinned CMake `FetchContent` fallback — ensures identical SDL3 across `forge` (Linux), `air15` (Homebrew), and GitHub Actions. |
| `AGS_SDK`, `DiscordGameSDK`, `GameSpy`, `sse2rvv`, `*.vcxproj*` | **DELETE (M1)** | Windows/AMD-only, unused, or dead MP dependencies. |

---

## 3. Architecture Enforcement Mechanics (Built in M0, Enforced Forever)

### 3.1 `CMakePresets.json` (Single Source of Truth for All Machines)
Define 6 presets so developers, `claude-worker`, and CI run identical commands (Linux presets pin `XRAY_LINKER=lld`, `XRAY_CXX_LIB=libstdc++`, and a shared `CCACHE_DIR`):
1. `linux-headless-debug` — `forge` daily fast loop (`Ninja`, `ccache`, `L0–L3 + CTest + backend/null`, no display needed).
2. `linux-asan-ubsan` — `forge` & CI memory/UB sanitizer run (`-fsanitize=address,undefined` on unit tests & headless smoke test).
3. `linux-release` — full Linux client build (verifies cross-platform parity).
4. `macos-arm64-debug` — `air15` daily incremental build (`Ninja`, `ccache`, `OpenGL` + `SDL2` in M0–M1 / `SDL3` from M2.4 + `OpenAL Soft`).
5. `macos-arm64-release` — `air15` & GitHub Actions release build (`Release` / `ReleaseMasterGold`, `-fstack-protector-strong`, `.app`/`.dmg`).
6. `macos-arm64-tracy` — `air15` profiling build (`-DXRAY_ENABLE_TRACY=ON`) for diagnosing M4 frame spikes.

### 3.2 `xr-dev check` (4-Metric Architecture Ratchet in `tools-rs/`)
Runs in CI and locally before every commit (`tools/ratchet_baseline.json` stores current ceilings; CI fails if any metric increases):
1. `root_src_include_targets`: count of CMake targets still containing `${XRAY_SOURCE_DIR}/src` or `${CMAKE_SOURCE_DIR}/src` in `target_include_directories` (upstream `2a8e51405` uses `${XRAY_SOURCE_DIR}/src`; starts at ~16 → target `0` in M4).
2. `forbidden_layer_includes`: count of `#include` directives crossing upward or laterally across L0–L4 (`L0` cannot include `L1..L4`; `L2` services cannot include peers or `L3..L4`; `L4` cannot include L0–L3 private `src/`).
3. `global_singleton_refs_l0_l3`: count of references to `GEnv`, `Device`, `Engine`, `pInput`, `Console`, `g_pGameLevel` inside L0–L3 (target `0` by end of M3).
4. `legacy_platform_macros`: count of `#ifdef XR_PLATFORM_WINDOWS` / `USE_DX11` / `XRCORE_API` / `XRENGINE_API` / `ShadowOfChernobylMode` / `ClearSkyMode` (target `0` by end of M1/M2).

### 3.3 `GEnv → EngineContext` Migration Pattern (`Bridge → Drain → Delete`)
Attempting to delete `GEnv` in a single PR would touch ~3,000 call sites and break compilation for weeks. Instead:
1. **Bridge (start of M3):** Introduce `struct EngineContext` in `L3: engine` owning `IPlatform*`, `IVfs*`, `IAudio*`, `IRender*`, `IPhysics*`, `IScriptEngine*`, `IUICore*`, `IDevTools*`. Make legacy `GEnv` fields point into `EngineContext` during transition.
2. **Drain (M3):** Refactor L0–L3 modules one by one to accept dependencies via constructor injection (`explicit AudioService(IVfs&, const ICdbQuery&)`). Ratchet prevents any new `GEnv` use in L0–L3.
3. **Delete (M4):** Route `L4: game/cop` engine calls through `EngineContext`, drop `src/Layers/xrAPI` and `src/Include/xrAPI/xrAPI.h` completely.

### 3.4 Code Quality & Subagent (`claude-worker`) Rules
- **Compiler Warnings:** Enable `-Wall -Wextra -Werror` **per-module** as each L0–L3 module is rebuilt (keep legacy warning suppression on `L4: game/cop` to avoid drowning in 5,000+ GSC-era warnings).
- **Formatting:** Enforce `.clang-format` on touched files in CI; register any bulk reformat commit SHA in `.git-blame-ignore-revs` so `git blame` remains useful.
- **ADRs (`docs/adr/`):** Short 1-page Architecture Decision Records (start with `ADR-0001` 5-layer DAG, `ADR-0002` PAL + SDL3, `ADR-0003` Two-layer Renderer, `ADR-0004` Static Single-Binary & Ratchet).
- **Delegation & `forge` Concurrency Rules:** Every `claude-worker` (`executor`) task = 1 atomic vertical slice (1 module or 1 pruning target), must run `xr-dev build linux-headless-debug --errors-only && xr-dev test && xr-dev check && xr-dev graph --scope-check origin/main` (or `cmake --build`/`ctest` before `M0.6`), and undergoes fresh-context `reviewer` inspection before acceptance by Antigravity. Because `forge` has **4 vCPU / 7.6 GiB RAM**, concurrent worktree builds must cap parallelism (`--jobs 2`) or serialize heavy C++ linking/`ASan` runs while sharing a single `CCACHE_DIR`.

---

## 4. Detailed Milestone Breakdown

### Milestone M0 — Environment, Repos, Baseline & Quality Harness

*Goal: Prepare both machines, lock legacy archive, verify baseline build & golden saves, and activate automated quality gates before touching a single engine class.*

| ID | Task | Size | Depends On | Target / Files |
|---|---|---|---|---|
| **M0.1** | **Bootstrap toolchain on `forge`** (user one-time `sudo apt install`: `cmake`, `ninja-build`, `clang`, `lld`, `clang-format`, `clang-tidy`, `ccache`, `pkg-config`, `gh`, `libsdl2-dev`, `liblzo2-dev`, `libjpeg-dev`, `libopenal-dev`, `libogg-dev`, `libvorbis-dev`, `libtheora-dev`, `libgl-dev`; plus `rustup`/`cargo` for `tools-rs/` `xr-dev`) | S | User approval | `forge` system packages |
| **M0.2** | **Verify GitHub SSH/`gh` access, enable Issues & archive legacy Gitea:** confirm `ssh -T git@github.com` and `gh auth status` (`repo` + `project` scopes; run `gh auth refresh -s project` if missing); enable Issues on the fork (`gh repo edit blackden/xray-16 --enable-issues`); rename + archive `ragnar/xray-16` → `ragnar/xray-16-legacy-gl` (read-only) | S | User SSH key | GitHub + Gitea |
| **M0.3** | **Initialize clean workspace & fork safety:** `git clone --recurse-submodules git@github.com:blackden/xray-16.git` into `/home/claude/fedorov_tech/games/openxray` (preserving `PLAN.md`, `ROADMAP.md`, `WORKFLOW.md`, `TOOLING.md`), create `main` branch off `dev` (`2a8e51405`), set `main` as default, run `gh repo set-default blackden/xray-16` (so PRs never target upstream `OpenXRay/xray-16`), and remove the 4 legacy upstream workflows (`.github/workflows/{cibuild,labeler,mirror,stylecheck}.yml`) | S | M0.2 | repo root + `.gitmodules` + `.github/workflows/` |
| **M0.4** | **Baseline builds (`forge` + `air15`):** ensure `brew install ccache sdl2` is installed on `air15` (baseline M0–M1 needs `sdl2` alongside `sdl3`), update `Brewfile` (`cmake`, `ninja`, `sdl2` for baseline M0–M1, `lzo`, `libogg`, `libvorbis`, `theora`, `jpeg-turbo`, `openal-soft`, `ccache`, `clang-format`), add `CMakePresets.json` (`XRAY_LINKER=lld`, `XRAY_CXX_LIB=libstdc++`, shared `CCACHE_DIR` on Linux; C++17 baseline) + minimal `xr-dev build` & `xr-dev air15` (`status`/`sync`/`build`/`logs`), verify clean baseline build in 1 directory on `air15` (~3–4 GB) and Linux build on `forge` | M | M0.1, M0.3 | `Brewfile`, `CMakePresets.json`, `tools-rs/` |
| **M0.5** | **Capture 5 Golden Acceptance Saves & Reference Screenshots on `air15`:** (1) Zaton daytime exterior, (2) heavy rain/storm, (3) night/underground flashlight, (4) combat + EFX audio, (5) menu/PDA/Russian input + save/load | S | M0.4 | local golden archive on `air15` |
| **M0.6** | **Land Day-1 Quality & Workflow Harness:** `.clang-format`, `.git-blame-ignore-revs`, `AGENTS.md` (≤150 lines), `.agents/skills/xray-dev/SKILL.md`, `CHANGELOG.md`, `docs/adr/0001..0004`, `docs/modules/` scaffold, GitHub Projects Kanban (`Backlog..Done`) + Milestones (`M0`–`M5`) + `.github/ISSUE_TEMPLATE/` + `pull_request_template.md`, `xr-dev` (`test`, `check`, `graph`) + `tools/ratchet_baseline.json`, `CTest` scaffold, dual `.github/workflows/ci.yml` (`ubuntu-latest` + `macos-latest` arm64, including `dtolnay/rust-toolchain` + `Swatinem/rust-cache` for `cargo test` and `xr-dev check`) | M | M0.4 | `.github/`, `tools-rs/`, `docs/`, `AGENTS.md` |

**M0 Exit Gate:**
- Both `ubuntu-latest` and `macos-latest` CI workflows are green on `main` (and all 4 legacy upstream workflows are gone).
- `xr-dev check` prints baseline metrics and exits `0`.
- Baseline CoP launches on `air15` and loads all 5 golden saves.

---

### Milestone M1 — The Great Pruning & Single-Binary Conversion

*Goal: Eliminate ~40% dead code and switch permanently to static single-binary builds so every subsequent refactor operates on a lean, noise-free codebase.*

| ID | Task | Size | Depends On | Target / Files |
|---|---|---|---|---|
| **M1.1** | **Remove dead platforms & DirectX renderers:** delete `xrRenderDX11`, `xrRenderPC_R4` *(do **not** delete `src/Layers/xrRender_R2` — `xrRender_GL` compiles ~30 shared deferred `.cpp` files from it; absorbed in `M3.3`)*, `AGS_SDK`, `DiscordGameSDK`, `sse2rvv` (clean `.gitmodules`), `editors`, `Include/editor`, `dummy`, `*.sln`, `*.vcxproj*`, `*.props`, `appveyor.yml`, `ArchLinux/`, `debian/`, plus `#ifdef XR_PLATFORM_WINDOWS` / `ANDROID` / `__EMSCRIPTEN__` / `FREEBSD` branches across `cmake/` and `src/` | L | M0.6 | `src/`, `Externals/`, `cmake/`, `.gitmodules` |
| **M1.2** | **Remove external multiplayer & GameSpy:** delete `src/xrGameSpy`, `Externals/GameSpy`, `src/utils/mp_*`, `src/utils/xrLC_Light` *(preserve `R_light.h` included by `xrRender_GL` — relocate it into `xrRender` or keep only `R_light.h` until `M3.3`)*, and MP game modes (`game_sv_deathmatch`/`tdm`/`ah`/`cta`, `game_cl_mp*`, `battleye`, `dedicated`, `CheckAvailableServices` DNS stall `#119`) | L | M1.1 | `src/xrGame/`, `src/xrNetServer/`, `Externals/` |
| **M1.3** | **Compact `xrNetServer` into thin local loopback:** remove dead socket/UDP/compression/auth files, keep clean in-memory `empty/NET_{Client,Server}` for single-player A-Life loop; eliminate 7s `net_Stop::remove_objects` 100-pump stall (`#56`) | M | M1.2 | `src/xrNetServer/` |
| **M1.4** | **Prune scattered `SoC`/`CS` branches in `xrGame`/`xrEngine`:** remove `ShadowOfChernobylMode` / `ClearSkyMode` runtime conditionals while explicitly preserving format version handling in `VFS`/archive/level loaders | L | M1.2 | `src/xrGame/`, `src/xrEngine/`, `src/xrUICore/` |
| **M1.5** | **Enforce static single-binary build:** lock `BUILD_SHARED_LIBS=OFF`, remove `dlopen` dynamic-module loading machinery, strip `XRCORE_API` / `XRENGINE_API` / `XRGAME_API` / `XRSOUND_API` / `XRCDB_API` export macro clutter, verify single executable links cleanly on `forge` and `air15` | M | M1.1–M1.4 | `CMakeLists.txt`, `src/**` |

**M1 Exit Gate:**
- `legacy_platform_macros` ratchet drops by >90%; repository compiles into **one static binary** on both `forge` (Linux) and `air15` (macOS arm64).
- All 5 golden CoP saves load and run cleanly on `air15`; level exit no longer stalls for 7s.
- Dual CI green.

---

### Milestone M2 — Layer 0 (`core`/`vfs`/`math`/`cdb`/`materials`) & Layer 1 (`platform` + SDL3)

*Goal: Turn the foundation layers (L0–L1) into textbook isolated modules with unit tests on `forge` and rock-solid SDL3 macOS/Linux windowing & input.*

| ID | Task | Size | Depends On | Target / Files |
|---|---|---|---|---|
| **M2.1** | **Isolate `L0: math`, `L0: cdb`, `L0: materials` & adopt C++20 on rebuilt modules:** merge `xrMiscMath` into `math`; sever `xrCDB → xrAPI/imgui` and `xrMaterialSystem → xrAPI`; remove root `src/` include directory from all three; enable `C++20` + `-Wall -Wextra -Werror` per rebuilt L0–L3 target | M | M1.5 | `src/math/`, `src/cdb/`, `src/materials/` |
| **M2.2** | **Split & harden `L0: core` + `L0: vfs`:** separate `vfs` (`LocatorAPI`, versioned `.db` archive reader, `GameDataResolver` adapted from `tmlev/macos-app-bundle` for `~/Games/STALKER-CoP` + `.app/Contents/Resources` shader overlay); port `_GetItem` stack-overflow fix + `-fstack-protector-strong`, log rotation (`#209`), empty `cfg_save` guard (`#47`); remove root `src/` include | L | M2.1 | `src/core/`, `src/vfs/` |
| **M2.3** | **Port & expand L0 `CTest` suite:** port all 7 CP1251/UTF-8 tests from legacy `tests/`, add unit tests for `.ltx` parser, versioned `.db` VFS lookup, `GameDataResolver` precedence, `cdb` raycast, and log rotation; verify under `linux-asan-ubsan` preset | M | M2.2 | `tests/core/`, `tests/vfs/`, `tests/cdb/` |
| **M2.4** | **Create `L1: platform` (`macos`, `linux`, `null`) + switch `SDL2 → pinned SDL3`:** introduce `IPlatform` / `IWindow` / `IInput` contract; replace `sdl2` with `sdl3` in `Brewfile`/CI + wire `find_package(SDL3 QUIET)` with pinned `FetchContent` fallback; migrate `xrCore`/`xrEngine` windowing, events, keyboard, mouse, displays from SDL2 to **SDL3** (referencing `yohji/feat/framegraph` patterns, adapted for OpenGL context) | L | M2.2 | `src/platform/`, `cmake/`, `Brewfile` |
| **M2.5** | **Resolve known macOS/SDL windowing & input defects:** implement `IsMainWindowEvent()` (`#220`), refresh-rate-aware `vid_mode` picker (`#221`), settings «Нет» resolution rollback (`#213`), Retina drawable vs logical coordinate mapping across Spaces & title-bar double-click (`#212`, `#116`, `#48`, `#100`), prevent title-bar drag capture (`#34`), side mouse buttons & trackpad scroll (`#122`), Russian keyboard layout & Backspace | M | M2.4 | `src/platform/`, `src/xrEngine/` |

**M2 Exit Gate:**
- `L0` (`core`, `vfs`, `math`, `cdb`, `materials`) and `L1` (`platform`) compile standalone on `forge` with **zero** root `src/` includes, `-Wall -Wextra -Werror`, and green `ASan + UBSan` `CTest`.
- On `air15` (M4 + macOS 27.x): Retina scaling, fullscreen Spaces switching, mouse capture/edges, title-bar drag, Cyrillic typing, Backspace, and resolution rollback all verified live.

---

### Milestone M3 — Layer 2 Services & Layer 3 (`engine` / `EngineContext`)

*Goal: Decouple all peer services (`audio`, `render`, `physics`, `scripting`, `ui_core`, `devtools`) and eliminate global singletons (`GEnv`, `Device`, `Engine`, `Render`, `Sound`) across L0–L3.*

| ID | Task | Size | Depends On | Target / Files |
|---|---|---|---|---|
| **M3.1** | **Introduce `EngineContext` bridge in `L3: engine`:** create `EngineContext` owning service interfaces; temporarily back legacy `GEnv` pointers from `EngineContext` (`Bridge` phase) so L2 services can migrate one by one without breaking builds | M | M2.5 | `src/engine/` |
| **M3.2** | **Rebuild `L2: audio` (`IAudio` + EFX/HRTF + `audio/null`):** sever `xrSound → src/xrEngine` and `xrAPI`; port `SoundRender_EffectsA_EFX` (EFX + HRTF on `OpenAL Soft`, remove legacy EAX); add `audio/null` for headless `forge` tests; expose active EFX/HRTF status flag (`#169`) | M | M3.1 | `src/audio/` |
| **M3.3** | **Split `L2: render` into `RenderFrontend` + `IRenderBackend`:** extract `xrParticles` upward `xrEngine` link; absorb the shared `src/Layers/xrRender_R2` files and `R_light.h` into `src/render/` and delete the legacy directories; separate scene/HOM/weather/lights (`RenderFrontend`, zero GL headers) from GPU API (`IRenderBackend`); implement `backend/null` for headless `forge` tests | L | M3.1 | `src/render/frontend/`, `src/render/backend_null/` |
| **M3.4** | **Harden `backend/opengl` (v1.0 Apple GL + Linux GL):** adapt `glHW` cleanly to SDL3 OpenGL 4.1 context; port missing legacy Apple GL fixes (`glHW.cpp`, `glr_screenshot.cpp`, `rgl_shaders.cpp`, `Rain.cpp`); move gamma/brightness/contrast to post-process shader instead of system gamma-ramp (`#214`); investigate & resolve `water_sbumpvolume.dds 0x500` / `VAO 0x502` (`#194`, `#46`), interior rain occlusion (`#36`), camera-bound light glitch (`#37`), and MacBook lid wake-from-sleep GL validation (`#168`) | L | M3.3 | `src/render/backend_opengl/`, `res/gamedata/shaders/gl/` |
| **M3.5** | **Isolate `L2: physics`, `L2: scripting`, `L2: ui_core`:** remove root `src/` includes and `xrAPI` links; inject dependencies into `ui_core` (breaking `ui_core → xrEngine/xrSound` cycle) and add Retina HiDPI `UI scale factor` (`#101`) | L | M3.1, M3.2, M3.3 | `src/physics/`, `src/scripting/`, `src/ui_core/` |
| **M3.6** | **Build `L2: devtools`:** port `DBG_TRACE`, `xrUnpack`, `xrCompress` (`#29`), ImGui dev panels (`ALifeInspector`, `WeatherGatePanel`, `RendererPlayground` without Cocoa hacks, clean ImGui input handoff `#210`), wire optional `Tracy` frame zones, display engine version in main menu (`#183`) | M | M3.3, M3.5 | `src/devtools/` |
| **M3.7** | **Complete `L3: engine` (Drain singletons + 3-layer shutdown):** finish removing `Device`/`Engine`/`Render`/`Sound`/`GEnv` globals inside L0–L3; implement deterministic reverse-order service teardown (`game → engine → L2 services → platform → L0`) + hang watchdog with `SIGUSR1` wake before `_exit` (`#63`, `#75`) | M | M3.2–M3.6 | `src/engine/` |
| **M3.8** | **Headless engine smoke test on `forge`:** boot `engine` with `platform/null` + `render/backend_null` + `audio/null`, verify VFS/script/service init & clean shutdown under `linux-asan-ubsan` in CI | M | M3.7 | `tests/engine/` |

**M3 Exit Gate:**
- `root_src_include_targets` = `0` for all L0–L3 modules; `global_singleton_refs_l0_l3` = `0`; zero forbidden L0–L3 includes.
- Headless engine boot/shutdown smoke test passes under `ASan + UBSan` on `forge` and `ubuntu-latest` CI.
- All 5 golden saves pass on `air15` with EFX+HRTF audio, post-process gamma, HiDPI UI scaling, wake-from-sleep check, and clean zero-hang exit.

---

### Milestone M4 — Layer 4 (`game/cop`) Boundary Lock, Packaging & v1.0 Acceptance

*Goal: Lock the outer boundary of `game/cop`, delete `xrAPI`/`GEnv` permanently, ship clean `.app`/`.dmg` packaging via CI, and pass full v1.0 acceptance.*

| ID | Task | Size | Depends On | Target / Files |
|---|---|---|---|---|
| **M4.1** | **Lock `L4: game/cop` boundary & delete `xrAPI`/`GEnv`:** route `game/cop` engine calls through `EngineContext` and public L0–L3 headers only; remove root `src/` include from `game/cop`; delete `src/Layers/xrAPI` and `src/Include/xrAPI/xrAPI.h`; fix bloodsucker water footstep splashes (`#40`) | L | M3.8 | `src/game/cop/`, delete `src/Layers/xrAPI/` |
| **M4.2** | **Packaging & user scripts:** port & simplify compact `Makefile`, `scripts/mac/package_app.sh` (single static binary + bundled `res/gamedata/` shaders + `openxray.icns` + `Info.plist`), `package_all_in_one.sh` (`.dmg`), `install-cop-steamcmd.sh`, `sample-hang.sh`, and `scripts/soak/save_load.sh` | M | M4.1 | `Makefile`, `scripts/mac/`, `scripts/soak/` |
| **M4.3** | **Automated GitHub Actions release pipeline:** extend `.github/workflows/ci.yml` + `release.yml` to build signed/ad-hoc `macos-latest` arm64 `.app` + `.dmg`, run `CTest` + `xr-dev check`, and publish versioned release artifacts | S | M4.2 | `.github/workflows/` |
| **M4.4** | **Full v1.0 Acceptance & Soak Run on `air15`:** download CI `.dmg` artifact fresh on `air15`, run 30-cycle `scripts/soak/save_load.sh` (memory leak / crash check), verify steady 60 FPS with `Tracy` without M4 Air thermal throttling across all 5 golden saves, verify clean quit 10/10 times | M | M4.3 | `air15` live verification |

**M4 Exit Gate (v1.0 Definition of Done):**
- Every ratchet metric for L0–L3 = `0`; `xrAPI` and `GEnv` deleted; `game/cop` depends only on `engine` + public L0–L3 contracts.
- CI `.app`/`.dmg` built on `macos-latest` arm64 passes fresh install + all 5 golden saves + 30-cycle save/load soak + lid-sleep test on M4 Air.
- Dual CI (`ubuntu-latest` + `macos-latest`) completely green, zero skipped tests.

---

### Milestone M5+ — Post-1.0 Roadmap (Owner-Approved Wave Order)

| Wave / Track | Scope | Rationale & Exit Gate |
|---|---|---|
| **M5.A — Native GPU (`backend_sdl_gpu`)** *(Complete, M5.A-1..M5.A-8 + `#123`)* | `xrRender_SDLGPU` on `SDL3`'s `SDL_GPU` API (Metal on macOS, Vulkan/Lavapipe on Linux) + `xrShaderCompiler` (`SPIR-V`/`MSL`) + `res/gamedata/shaders/gpu/` `#version 450` corpus + FLIP/`shader_census` certification | Legacy OpenGL renderer (`renderer_r3`), legacy GLSL shader tree, and 85 dead assets retired in `#123`; `renderer_sdl_gpu` is sole hardware default |
| **Wave 1: M5.QA-2 — Mechanical QA Shield** *(Complete, `#127–#130`, PRs `#131–#134`)* | Fail-closed `llvm-symbolizer` on `hal test --asan --all` (R1), default `MTL_DEBUG_LAYER=1` + `METAL_DEVICE_WRAPPER_TYPE=1` in macOS `verify` (R2), non-rewritable git history policy (R3), scoped `--fix-format` (R4), golden `.xr` SHA-256 round-trip gate `xr-dev hal xr-golden` (R5), self-contained `core/FS.h` & test external-link hygiene (R6), CI sync, and `pak_legacy_allowlist.json <= 4` ceiling (R8) | Completed alongside `#127` (`PolyForm-Noncommercial-1.0.0` legal package & vendored MIT `lzokay` replacing system GPL LZO2) |
| **Wave 2: M5.E — Multicore Job System & 3-Phase Frame** (`#135–#138`, *integrating `#137`*) | Lock-free Chase-Lev work-stealing `TaskManager`, Cilk-style `ParallelFor`, atomic `CRandom`, shared-read `ISpatial_DB`, 3-phase `CRenderDevice` frame (`seqPhase1Read`, `mt_job_system`), thread-safe particle/skeleton/rain/AI prep, Phase-2 LuaJIT/UI exclusivity, and `[GOLDEN] CPU_STATS` telemetry | Decouples single-core CPU `FrameMove` bottleneck; certified via `linux-tsan` (0 races, 0 `src/` suppressions), `linux-asan-ubsan`, `linux-ubsan-opt`, `hal diff`/`xr-golden`/`hal qa`, and Apple M1 `FrameMove` A/B telemetry |
| **Wave 3: M5.F — `IPhysicsWorld` + Jolt Physics** | Abstract L2 physics behind `IPhysicsWorld` and add a modular Jolt Physics backend replacing legacy ODE (`Externals/ode`) incrementally behind a `cvar` | Removes legacy single-thread ODE bottleneck and prepares thread-safe broadphase queries for the M5.E job graph |
| **Wave 4: M5.D — `game/cop` A-Life 2.0 & Remaining `.xr` Open Formats** | Incrementally refactor `game/cop` (UI/PDA, weapons/ballistics, A-Life 2.0 simulation) and complete remaining bidirectional `.xr` <-> `.toml` open formats beyond `#125` | Runs on top of the M5.QA-2 shield, M5.E multicore frame loop, and M5.F physics contract |
| **Wave 5: M5.B — Windows (`platform/windows/`) & M5.C — Unified Trilogy (`game/cs`, `game/soc`)** | Implement `IPlatform` on Windows (`SDL3` + `OpenAL Soft`) + Windows CI preset; add `game/cs` and `game/soc` modules selectable over shared L0–L3 engine and versioned VFS | Zero `#ifdef WINDOWS` or `if (ShadowOfChernobylMode)` branches leak into L0–L3 |

---

## 5. Proactive Proposals (Gaps Identified Beyond `PLAN.md`)

These 9 items were not in `PLAN.md` and emerged directly from inspecting `forge`, `CMakeLists.txt`, and the 51 legacy Gitea issues. Recommended to adopt all 9:

1. **Forge C++ Toolchain Bootstrap (M0.1 — hard blocker):** `forge` currently lacks `cmake`, `ninja`, `clang`/`clang-format`/`clang-tidy`, `ccache`, and Linux audio/codec dev packages. Adding an explicit one-time `apt` bootstrap step in M0 unblocks local compilation and `CTest` on `forge`.
2. **Pinned `SDL3` Dependency Strategy (M2.4):** Linux distros often lag behind Homebrew on `libsdl3-dev`. Using `find_package(SDL3 QUIET)` with a pinned CMake `FetchContent` fallback guarantees identical SDL3 behavior on `forge`, `air15`, and CI.
3. **Complete Subsystem Mapping (Section 2):** Explicitly placing `xrCDB`, `xrMaterialSystem`, `xrParticles`, `xrUICore`, `xrAICore`, `xrServerEntities`, `xrMiscMath`, and `xrNetServer/empty` prevents orphan directories and exposes real cycles (`xrCDB → imgui/xrAPI`, `xrSound → src/xrEngine`, `xrUICore → xrEngine/xrSound`) upfront.
4. **Root `src/` Include Removal + 4-Metric `xr-dev check` (Section 3.2):** Simply writing conventions in docs fails over time; stripping `${XRAY_SOURCE_DIR}/src` (and `${CMAKE_SOURCE_DIR}/src`) from each module's `target_include_directories` turns the compiler itself into the architectural boundary enforcer.
5. **`CMakePresets.json` + `ASan/UBSan` + `Tracy` (Section 3.1):** Standardizes all build commands across `forge`, `air15`, `claude-worker`, and CI; catches memory/UB regressions automatically during deep C++ refactoring and gives objective M4 frame-time telemetry.
6. **`.git-blame-ignore-revs` + Per-Module `-Werror` (Section 3.4):** Keeps `git blame` readable after formatting passes and lets us enforce strict zero-warning hygiene on rebuilt L0–L3 modules without drowning in legacy `xrGame` warnings.
7. **Absorb 12 Proven macOS/GL/UX Fixes from Legacy Issues:** Rather than rediscovering old bugs, bake log rotation (`#209`), shader post-process gamma (`#214`), HiDPI `UI scale factor` (`#101`), refresh-rate picker (`#221`), `IsMainWindowEvent()` (`#220`), lid wake-from-sleep GL check (`#168`), 7s `net_Stop` fix (`#56`), `SIGUSR1` watchdog (`#75`), menu version tag (`#183`), `xrCompress` (`#29`), `cfg_save` guard (`#47`), and bloodsucker water splashes (`#40`) directly into M1–M4.
8. **30-Cycle Save/Load Soak Test (`scripts/soak/save_load.sh`):** Port the legacy soak harness into M4 acceptance to catch subtle teardown leaks and `ALife` reload crashes before tagging v1.0.
9. **Bundled `res/gamedata/` Shader Precedence Verification:** Verify in M2/M4 that engine-owned GLSL shaders and configs packaged inside `.app/Contents/Resources/` cleanly override or complement vanilla `~/Games/STALKER-CoP` archives without user manual copying.

---

## 6. Risk Register & Mitigations

| Risk | Severity | Mitigation |
|---|---|---|
| **Long broken-build stretch during M1 pruning or M3 `GEnv` drain** | High | Mandatory `Bridge → Drain → Delete` pattern; every PR must keep `linux-headless-debug` + `macos-arm64-debug` green. |
| **Subtle Lua script / save breakage while pruning `SoC`/`CS`/MP from `xrGame`** | High | Keep local `loopback` (`xrNetServer/empty`) intact; never touch `CSE_Abstract` serialization layout; verify all 5 golden `.scop` saves after every M1/M4 slice. |
| **Apple OpenGL 4.1 deprecation or macOS 27.x driver quirks (wake-from-sleep, VAO `0x502`)** | Medium | Explicit wake-from-sleep & GL error audit in M3.4; `IRenderBackend` keeps `backend/sdl_gpu` (Metal) decoupled and ready for M5.A. |
| **`forge` vs `air15` environment drift (SDL3 / compiler versions)** | Medium | `CMakePresets.json` + pinned `SDL3` + dual GitHub Actions CI catch drift on every push. |
| **Scope creep into `game/cop` internals before v1.0** | High | Hard line in M4: only outer boundary + MP/`SoC`/`CS` pruning + critical bugfixes before v1.0; internal `game/cop` rewrite strictly deferred to M5.D. |
| **Disk bloat on 256 GB M4 Air (`air15`)** | Medium | Enforce single incremental build directory (~3–4 GB) on `air15`, log rotation (`#209`), and keep heavy `ASan` / `CTest` loops on `forge`. |
| **OOM on `forge` (4 vCPU / 7.6 GiB RAM) during parallel worktree builds** | Medium | Cap parallel `xr-dev build` jobs to `--jobs 2` when multiple workers build concurrently (or serialize heavy links/`ASan`), and share one `CCACHE_DIR`. |
| **Accidental PR against upstream `OpenXRay/xray-16` (fork default)** | Medium | Run `gh repo set-default blackden/xray-16` in `M0.3`, always pass `-R blackden/xray-16 -B main` to `gh pr create`, and remove legacy upstream workflows on `main`. |
