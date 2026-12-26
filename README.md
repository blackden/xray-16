[English](README.md) | [Русский](README.ru.md)

# OpenXRay Modular

**Native macOS Apple Silicon (`arm64`) & Linux engine for S.T.A.L.K.E.R.: Call of Pripyat (`1.6.02`) — rebuilt as a strict 5-layer static modular monolith.**

[![Release](https://img.shields.io/github/v/release/blackden/xray-16?label=Release)](https://github.com/blackden/xray-16/releases/latest)
![macOS](https://img.shields.io/badge/macOS-Apple%20Silicon%2014%2B-000000?logo=apple)
![Linux](https://img.shields.io/badge/Linux-x86__64-FCC624?logo=linux&logoColor=black)
![SDL3](https://img.shields.io/badge/Platform-SDL3-1A5FB4)
![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus)
[![License](https://img.shields.io/badge/License-GSC%20NC%20%2B%20MIT%20%2B%20PolyForm--NC--1.0.0-lightgrey)](License.txt)
<!-- Dual-Contour Variant 4: see License.txt and NOTICE -->

---

## 1. Architecture (`5`-Layer Unidirectional DAG)

Forked from [OpenXRay/xray-16](https://github.com/OpenXRay/xray-16) and stripped of ~307k net lines of legacy code (`Win32`, `DirectX`, `R1`–`R4`, `GameSpy` / external multiplayer, `FreeBSD`, `Android`, `WebGL2`, and `SoC`/`CS` runtime branches) to build a single static binary (`xr_3da`, 25 CMake `STATIC` libraries) where dependencies point strictly downward (`L4 -> L3 -> L2 -> L1 -> L0`).

```mermaid
flowchart TD
    L4["L4: game/cop (xrGame, xrServerEntities, xrAICore)"]
    L3["L3: engine (EngineContext, main loop, 3-layer shutdown)"]
    L2["L2: Independent Services (render/backend_sdl_gpu, audio, physics, scripting, ui_core, devtools)"]
    L1["L1: platform (SDL3, macos / linux / null)"]
    L0["L0: Foundation (core, vfs, math, cdb, materials)"]

    L4 --> L3
    L3 --> L2
    L3 --> L1
    L3 --> L0
    L2 --> L1
    L2 --> L0
    L1 --> L0
```

| Architectural Invariant | Verified Value | Details |
| :--- | :---: | :--- |
| CMake `STATIC` modules (`BUILD_SHARED_LIBS=OFF`) | `25` | Single-binary `xr_3da` with zero `dlopen` / `*_API` DLL splits |
| Module dependency cycles | `0` | Strictly acyclic downward graph across all 25 targets |
| Forbidden cross-layer / lateral `#include`s | `0` | L2 services (`render`, `audio`, `physics`, etc.) are decoupled peers |
| L0–L3 global singletons (`GEnv` / `Device` / `Engine`) | `0` | `xrAPI.h` and `GEnv` deleted; `L4` locked to `EngineContext` |
| Legacy platform macros (`Win32` / `DX` / `R1`–`R4`) | `0` | Enforced continuously by `xr-dev check` |
| Root `src/` `#include` directory leaks | `0` | Modules communicate strictly through public `include/<mod>/` headers |

Design records and module contracts:
- ADRs: [0001 Five-Layer DAG](docs/adr/0001-five-layer-dag.md), [0002 PAL & SDL3](docs/adr/0002-pal-and-sdl3.md), [0003 Two-Layer Renderer](docs/adr/0003-two-layer-renderer.md), [0004 Static Binary & Ratchet](docs/adr/0004-static-single-binary-and-ratchet.md)
- Module specifications: [docs/modules/README.md](docs/modules/README.md)

---

## 2. Key Differences from Upstream

- **Focused Scope:** Single-player **S.T.A.L.K.E.R.: Call of Pripyat (`1.6.02`)** only on **macOS Apple Silicon** and **Linux**. Separating `L0`–`L3` allows future game modules or platform/render backends to be added cleanly without re-introducing `#ifdef` branches into `game/cop`.
- **`SDL3` Platform Layer & Clean Exit:** Native windowing, text input, Retina HiDPI UI scaling (`ui_scale`), and a 3-layer shutdown sequence with a watchdog (`KERNEL:QUIT`, zero hung processes).
- **Native SDL_GPU Renderer (`backend_sdl_gpu`):** Metal on Apple Silicon and Vulkan on Linux with a unified `#version 450` shader corpus (`res/gamedata/shaders/gpu/`) compiled via `xrShaderCompiler` to `MSL`/`SPIR-V` behind `IRenderBackend`.
- **OpenAL Soft Audio Polish:** Automatic HRTF selection for headphones (`ALC_DONT_CARE_SOFT` + `snd_hrtf`), 64 sound channels (`snd_targets`), and fixed 2D emitter priorities.
- **POSIX / APFS Cyrillic & Vanilla CoP Support:** `CP1251` <-> `UTF-8` filename normalization for saves/screenshots, and no-op Lua shims so unmodified vanilla CoP main menu/options scripts boot cleanly without GameSpy.
- **ARM64 `-O3` Correctness:** Explicit SIMD lane padding and `SSE2NEON_PRECISE_MINMAX` in `xrCDB` / `ISpatial`, plus `std::memcpy` strict-aliasing fixes in `Fbox3::Pick2` / `Fbox2::Pick2` for OBB interaction raycasts (doors, crates, buttons).

---

## 3. Download & Quick Start (macOS Apple Silicon)

1. Download **`OpenXRay-1.0.1-macOS-arm64.dmg`** (or `-app.zip`) from the [Latest Release](https://github.com/blackden/xray-16/releases/latest).
2. **Supply your own Call of Pripyat game files** (no copyrighted assets are bundled). Place your `STALKER-CoP/` directory containing `fsgame.ltx` in one of:
   - `~/Games/STALKER-CoP/`
   - Next to `OpenXRay.app`
   - Or point `OPENXRAY_FSGAME_LTX=/path/to/STALKER-CoP/fsgame.ltx`
3. Install `OpenXRay.app`. Because the app bundle is ad-hoc signed rather than notarized with an Apple Developer ID, clear the Gatekeeper quarantine flag once if macOS blocks the first launch:
   ```bash
   xattr -dr com.apple.quarantine /Applications/OpenXRay.app
   ```

---

## 4. Building from Source

### macOS Apple Silicon (`arm64`, macOS 14+)
```bash
brew bundle --file=Brewfile
git submodule update --init --recursive
cmake --preset macos-arm64-release
cmake --build --preset macos-arm64-release --parallel 4
ctest --test-dir build/macos-arm64-release --output-on-failure
# Optional: assemble standalone OpenXRay.app bundle
make package
```

### Linux `x86_64` (Clang + lld + Ninja)
Presets in `CMakePresets.json`: `linux-headless-debug`, `linux-asan-ubsan`, and `linux-release`.
```bash
cmake --preset linux-release
cmake --build --preset linux-release
ctest --test-dir build/linux-release --output-on-failure
```

Architecture, formatting, and dependency graph checks run via `xr-dev check` and `xr-dev graph` (see [TOOLING.md](TOOLING.md)).

---

## 5. Verification & Quality Gates

- **Unit & Sanitizer Suites:** `25/25` CTest pass on Linux (`Debug`, `ASan+UBSan`, `Release -O3`) and macOS Apple Silicon (`Release -O3`), covering Core, VFS UTF-8, `Fbox` `-O3` ray picking, CDB SIMD raycasts, Platform, Audio, Render, Scripting, Physics, UI, DevTools, and Engine lifecycle.
- **macOS Acceptance:** Verified on Apple M1 (`Release -O3`) across 5 golden scenes (`0` fatal/Lua/GL errors), 30 save/load soak cycles (`0` leaks/errors), 10/10 clean quits, and vanilla Call of Pripyat playthrough.
- **Static Ratchet:** `xr-dev check` enforces `0` forbidden layer includes, `0` L0–L3 global singletons, `0` legacy platform macros, and `0` root `src/` includes.

---

## 6. Roadmap (`v2.0`) & Changelog

- **Next Milestone (`M5`):** Native **`backend/sdl_gpu`** renderer (**Metal** on macOS, **Vulkan** on Linux) behind the isolated `L2 render` interface, retiring legacy OpenGL shaders on Apple Silicon.
- Full roadmap and release history: [ROADMAP.md](ROADMAP.md) | [CHANGELOG.md](CHANGELOG.md)

---

## 7. Credits & License

This is a fan-made open-source project and is not affiliated with GSC Game World.

- **[GSC Game World](https://www.gsc-game.com/)** — creators of the S.T.A.L.K.E.R. series.
- **Loxotron** — for making the original X-Ray Engine sources available.
- **[OpenXRay Team & Contributors](https://github.com/OpenXRay/xray-16/graphs/contributors)** — years of 64-bit, Linux, macOS, OpenGL, and bugfix work on [OpenXRay/xray-16](https://github.com/OpenXRay/xray-16) that this modular fork is built upon.

Licensed under the original GSC / OpenXRay non-commercial license — see [License.txt](License.txt).
