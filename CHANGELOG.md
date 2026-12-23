# Changelog

All notable changes to the Modular X-Ray Engine (`blackden/xray-16`) are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

## [0.3.0-m3] - 2026-12-23

### M3 — Layer 2 Services & Layer 3 `engine`
- **M3.1 (`#33`, PR #42, `c9e7902fa`):** Introduced `xray::engine::EngineContext` (`src/xrEngine/EngineContext.hpp`) as the non-owning L3 service table bridging engine, renderer, sound, input, console, and game level pointers across initialization and teardown (`docs/modules/engine.md`).
- **M3.2 (`#34`, PR #43, `ab916397f`):** Isolated L2 `audio` (`src/audio/`, `docs/modules/audio.md`) behind `IAudio` with OpenAL Soft (`EFX` + `HRTF`) and headless `audio/null`, deleted legacy `xr_cda`/`xr_streamsnd`/`MusicStream`/`EAX` dead code, and added `tests/audio/audio_null_test.cpp`.
- **M3.3 (`#35`, PR #44, `97ce06608`):** Split L2 `render` (`src/render/`, `docs/modules/render.md`) into `xrRenderFrontend` (`IRenderFrontend`), `IRenderBackend`, `xrRenderNull`, `xrRender_GL`, and L0-only `xrParticles`; deleted `src/Layers/xrRender_R2/` and absorbed `src/Layers/xrRender/R_light.h` into `src/render/frontend/include/render/frontend/R_light.h`; added `tests/render/render_null_test.cpp`.
- **M3.4 (`#36`, PR #45, `fecc862b2`):** Isolated `xrRender_GL` (`backend_opengl`) behind `IRenderEngineHost` with zero L3/L4/peer-L2 or root `src/` includes; ported Apple GL 4.1 fixes (persistent `m_defaultVAO`, CPU RGBA8 decoding for compressed 3D textures, explicit `*_QUALITY` macros, post-process color grading, wake context validation, raycast rain cover rejection, and texel-snapped near sun map); added `tests/render/render_color_grading_test.cpp`.
- **M3.5 (`#37`, PR #46, `77d2e3743`):** Isolated L2 `physics` (`src/physics/`, `IPhysics`), `scripting` (`src/scripting/`, `IScriptEngine`, disabled ASan/UBSan on vendored `xrLuaJIT`), and `ui_core` (`src/ui_core/`, `IUICore` + `UIContext`, Retina HiDPI `ui_scale`, and `PhysicsScriptExport` static-link anchor); added `docs/modules/{physics,scripting,ui_core}.md` and `tests/{physics,scripting,ui_core}/`.
- **M3.6 (`#38`, PR #47, `c71cf459a`):** Isolated L2 `devtools` (`src/devtools/`, `IDevTools`/`IDevToolsHost`, `RendererPlayground`, `WeatherGatePanel`, `ALifeInspector`, `GLErrorRing`, `DBG_TRACE`, `BuildInfo` `XRAY_FORK_VERSION`), split ImGui into `xrImGui` core + `xrImGuiGL`, and ported `xrCompress`/`xrUnpack` (`xrDevToolsArchive`) without `CLocatorAPI`; added `docs/modules/devtools.md` and `tests/devtools/devtools_test.cpp`.
- **M3.7 (`#39`, PR #48, `8bc683c16`):** Completed L3 `engine` (`src/engine/`, moving `xrEngine` and `xrNetServer` loopback to C++20 `-Wall -Wextra -Werror` with zero root `src/` includes), removed `src/Layers/xrAPI/` and all L0–L3 global singletons (`EngineRuntime`, L4 mirror in `xrServerEntities/legacy/EngineGlobals.hpp` + `xrGame/legacy_globals.cpp`), and added 3-layer deterministic shutdown plus the POSIX `SIGUSR1` main-thread hang watchdog.
- **M3.8 (`#40`, PR #49):** Forced `MEMORY_ALLOCATOR=standard` whenever `XRAY_USE_ASAN=ON` (`cmake/XRay.Compiler.GNULike.cmake` and `linux-asan-ubsan` preset) to prevent mimalloc + ASan/LSan conflicts, fixed `USE_PURE_ALLOC` over-aligned allocations via `posix_memalign` (`src/core/src/xrMemory.cpp`) and headless `CInput` SDL guards (`src/engine/src/x_ray.cpp`, `src/engine/src/xr_input.cpp`), configured `.github/workflows/ci.yml` to run `Fast Checks (xr-dev + Rust)` on `push`/`pull_request` to `main` and `Linux C++ Build & Tests (Debug + ASan/UBSan)` on nightly `schedule` (`cron: '0 0 * * *'`) + `workflow_dispatch`, added `tests/engine/engine_smoke_test.cpp`, and locked `tools/ratchet_baseline.json`.

### M3 Architecture Ratchet Delta (`M2 -> M3`)
- `root_src_include_targets`: `12 -> 2` (`-10`; L4 `xrGame` and `xrAICore` only)
- `forbidden_layer_includes`: `207 -> 0` (`-100%`)
- `global_singleton_refs_l0_l3`: `1363 -> 0` (`-100%`)
- `legacy_platform_macros`: `0 -> 0`

### M3 Retrospective
- **What accelerated us:** Strict per-module L2/L3 passports (`docs/modules/`), isolated `xrDevTools`/`xrRenderNull`/`audio/null` headless backends for CTest, and `hal9000` + `air13` parallel verification catching macOS `ld64` dead-stripping and ASan/UBSan defects immediately.
- **What slowed us:** Static-library dead-stripping on Apple `ld64` (`PhysicsScriptExport`), vendored `xrLuaJIT` + `mimalloc` sanitizer incompatibilities under `linux-asan-ubsan`, and cross-layer header leakage through `xrAPI` / `Engine.h` before `EngineRuntime` drained L0–L3 singletons.
- **WORKFLOW.md / Process Tweak:** Require every L2/L3 isolation PR to verify both `linux-headless-debug` and `linux-asan-ubsan` CTest runs on `hal9000` (backed by nightly/manual CI runs with `--no-tests=error`) and keep L4 static script-export objects explicitly anchored in `xrGameModule::initialize()`.

## [0.2.0-m2] - 2026-12-23

### M2 — Layer 0 & Layer 1 (`platform` + SDL3)
- **M2.1 (`#23`, PR #28, `e6334911a`):** Isolated L0 `math`, `cdb`, and `materials` into static C++20 `-Wall -Wextra -Werror` libraries with strict public include boundaries, zero root `src/` includes, and module passports (`docs/modules/{math,cdb,materials}.md`).
- **M2.2 (`#24`, PR #29, `98971ba0e`):** Split L0 `core` + `vfs` via `core::VfsHooks` (`docs/modules/{core,vfs}.md`), enabled global `-fstack-protector-strong`, and hardened `_CopyVal`/`_GetItem`, log rotation (`<=5`), `GameDataResolver` + `-overlaypath` rebasing, `cfg_save` atomic writes, C++20 UTF-8 conversion, `FixedMap.h`, and `Bone.hpp`.
- **M2.3 (`#25`, PR #30, `5f9086e1c`):** Enabled CTest (`tests/{core,vfs,cdb}/`), ported 7 core text/buffer tests plus `core_hardening`, `vfs_hardening`, and `cdb_raycast`, and fixed a 148-byte shutdown leak (`CloseLog()` ordering), POSIX `0666` file permissions, and overlay separator restoration under `linux-asan-ubsan` on `hal9000`.
- **M2.4 (`#26`, PR #31, `9d1f198a9`):** Created L1 `platform` (`macos`, `linux`, `null`, `sdl`) implementing `IPlatform`/`IWindow`, removed SDL from L0, migrated SDL2 to pinned SDL3 (`3.4.22` fallback / system `>=3.2`), wired headless `-platform null` clean exit, and added `docs/modules/platform.md`.
- **M2.5 (`#27`, PR #32, `62f84b203`):** Resolved macOS/SDL3 windowing, Retina 2x high-DPI scaling, native Cocoa Spaces (`SDL_HINT_VIDEO_MAC_FULLSCREEN_SPACES`, Desktop Space fullscreen without exclusive `CGDisplayMode` freeze, `ENTER`/`LEAVE_FULLSCREEN` state sync), usable-bounds clamping, `glBlitFramebuffer` scissor reset, focus/mouse grab, trackpad scroll accumulation, `MOUSE_4`/`MOUSE_5`, and Cyrillic/Backspace/clipboard input, plus `tests/platform/` and integer Retina-scale SSIM comparison in `xr-dev mac verify`.

### M2 Architecture Ratchet Delta (`M1 -> M2`)
- `root_src_include_targets`: `16 -> 12` (`-4`)
- `forbidden_layer_includes`: `224 -> 207` (`-17`)
- `global_singleton_refs_l0_l3`: `1379 -> 1363` (`-16`)
- `legacy_platform_macros`: `0 -> 0`

### M2 Retrospective
- **What accelerated us:** Remote parallel builds/tests on `hal9000` (`linux-headless-debug` + `linux-asan-ubsan`) and `air13` (`macos-arm64-debug` + 5-scene `xr-dev mac verify`), reference parity checks against `ragnar/xray-16-legacy-gl`, and scale-invariant Retina `luma_grid` SSIM in `xr-dev`.
- **What slowed us:** 1x vs 2x Retina drawable mismatch against M0.5 frozen `1280x720` references, dynamic explosion phase variance on `golden_04_combat_efx`, and rebuilding `xrGame` on 2-vCPU `forge` whenever `device.h` changed.
- **WORKFLOW.md / Process Tweak:** Keep multi-TU `xrGame` rebuilds off `forge` (route `device.h` / core header builds directly to `hal9000` + `air13`) and keep golden scene captures/thresholds explicitly aligned with Retina high-DPI rendering.

## [0.1.0-m1] - 2026-12-22

### M1 — The Great Pruning & Single-Binary Conversion
- **M1.1 (`#5`, PR #17, `28840110e`):** Removed dead platforms (`Win32`, `Android`, `WebGL2`, `FreeBSD`, `Haiku`, `RISC-V`), DirectX renderers (`xrRenderDX11`, `xrRenderPC_R4`), legacy `editors`/`Include/editor`/`dummy`, unused externals (`AGS_SDK`, `DiscordGameSDK`, `sse2rvv`), and IDE/distro manifests (`*.sln`, `*.vcxproj*`, `ArchLinux/`, `debian/`, `appveyor.yml`). Preserved `src/Layers/xrRender_R2/` until M3.3.
- **M1.2 (`#6`, PR #18, `0987084ab`):** Removed external multiplayer subsystems (`src/xrGameSpy/`, `Externals/GameSpy/`, temporary M0 `Externals/GameSpy_apple_thread.c`, `src/xrGame/gamespy/`, `src/utils/mp_*`), `dedicated`/`CheckAvailableServices` stalls, MP game modes, and `src/utils/xrLC_Light/` after relocating `R_light.h` to `src/Layers/xrRender/R_light.h`.
- **M1.3 (`#7`, PR #19, `3bb7ca84f`):** Compacted `xrNetServer` into a thin in-memory loopback (`empty/`), eliminating the 7-second `CLevel::remove_objects()` 100-pump shutdown stall (`#56`) while preserving `CSE_Abstract` serialization layout.
- **M1.4 (`#8`, PR #20, `7e1cc179f`):** Pruned scattered `ShadowOfChernobylMode` / `ClearSkyMode` / `CallOfPripyatMode` / `USE_SHOC_RESOURCES` branches across 47 files in `xrGame`, `xrEngine`, and `xrUICore`, retaining VFS `.db`/`.xdb` versioned archive readers.
- **M1.5 (`#9`, PR #21, `af89bb882`):** Enforced static single-binary builds (`BUILD_SHARED_LIBS=OFF FORCE`), deleted dynamic plugin loader (`src/xrCore/ModuleLookup.{hpp,cpp}` and `-ldl`), and stripped 370+ `*_API` / `*_EXPORTS` macros across 377 files (preserving `XRGAME_EXPORTS` on `xrGame`/`xrServerEntities` until M4). Verified zero `xr*.so`/`xr*.dylib` engine dependencies in `xr_3da` on Linux and macOS, plus 5/5 golden scenes PASS on `air13`.

### M1 Architecture Ratchet Delta (`M0 -> M1`)
- `root_src_include_targets`: `18 -> 16` (`-2`)
- `forbidden_layer_includes`: `244 -> 224` (`-20`)
- `global_singleton_refs_l0_l3`: `1585 -> 1379` (`-206`)
- `legacy_platform_macros`: `957 -> 0` (`-100%`)

### M1 Retrospective
- **What accelerated us:** Isolated git worktrees for disjoint slices (`#7` + `#8` in parallel), `--jobs 2` + shared `CCACHE_DIR` on `forge`, and `xr-dev mac` 5-scene automated golden verification (`autotest.json` + SSIM + `gl_errors_count`).
- **What slowed us:** Apple `ld64` stricter symbol visibility after pruning (`xrServer.cpp` missing cvars, static `ScriptExporter` linkage) compared to Linux ELF, plus legacy `.xr-dev` / local `.so`/`.dylib` artifacts accumulating across shared/incremental builds.
- **WORKFLOW.md / Process Tweak:** Run an explicit `ld`/`otool` + stale shared-library cleanup pass (`xr*.so` / `xr*.dylib`) and validate `air13` build-dir footprint at every single-binary or linker-boundary milestone closeout.

### M0 — Repository Setup, Baseline & Quality Harness
- Forked `OpenXRay/xray-16:dev` (`2a8e51405`) into `blackden/xray-16` (`main` default branch) while preserving full OpenXRay/GSC git history.
- Added `CMakePresets.json` (`linux-headless-debug`, `linux-asan-ubsan`, `linux-release`, `macos-arm64-debug`, `macos-arm64-release`, `macos-arm64-tracy`) and macOS `Brewfile`.
- Added `tools-rs/crates/xr-dev` CLI for bounded builds, testing, architecture ratchet verification, dependency graphing, and `air15` macOS testing.
- Established Day-1 engineering harness: `.clang-format`, `.git-blame-ignore-revs`, `AGENTS.md`, `.agents/skills/xray-dev/SKILL.md`, ADRs `0001`–`0004`, module passport scaffold (`docs/modules/`), GitHub Issue/PR templates, and dual CI (`ubuntu-latest` + `macos-latest`).
