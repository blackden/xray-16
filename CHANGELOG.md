# Changelog

All notable changes to the Modular X-Ray Engine (`blackden/xray-16`) are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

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
