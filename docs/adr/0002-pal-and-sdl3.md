# ADR-0002: Platform Abstraction Layer (`platform/`) and Pinned SDL3

- **Status:** Accepted
- **Date:** 2026-12-21

## Context
Platform-specific code (`#ifdef XR_PLATFORM_WINDOWS`, legacy Win32/COM, `FreeBSD`, `Android`, `Emscripten`) was scattered across `xrCore`, `xrEngine`, and renderers, while SDL2 exhibited persistent macOS Apple Silicon issues (Spaces/Retina coordinate mismatches, window-focus/main-window event bugs, refresh-rate selection, title-bar drag capture, and Cyrillic keyboard/Backspace quirks). A prior 3,500-line custom Cocoa replacement proved too costly to maintain.

## Decision
1. Isolate all OS integration behind a single **Layer 1 `platform/`** module (`platform/macos/`, `platform/linux/`, `platform/null/`) exposing `IPlatform`, `IWindow`, and `IInput` interfaces.
2. Permanently prune `Win32`/COM/`DirectX`, `Android`, `WebGL2`/Emscripten, and `FreeBSD`/`OpenBSD` branches; keep `platform/windows/` (~500–1,000 LOC over `SDL3`) cleanly addable post-1.0 (`M5.B`).
3. Standardize windowing, displays, input, and lifecycle on **pinned SDL3** (migrating from baseline SDL2 in `M2.4` via `find_package(SDL3 QUIET)` with a pinned CMake `FetchContent` fallback), while retaining `platform/null/` for headless CI smoke tests.

## Consequences
- **Gains:** Eliminates `#ifdef` sprawl in L0/L2–L4, unifies macOS (`air15`) and Linux (`forge`/CI) window/input behavior on SDL3 without maintaining custom Cocoa Objective-C++, and enables headless `Engine` testing via `platform/null/`.
- **Trade-offs:** Baseline M0–M1 remains temporarily on `sdl2` until `M2.4`; Linux distros lacking `libsdl3-dev` incur a one-time pinned `FetchContent` build.
- **6-Month Maintenance Cost:** Low — one small `platform/` module and pinned SDL3 version shared identically across `forge`, `air15`, and GitHub Actions.
