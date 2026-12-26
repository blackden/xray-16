# AGENTS.md — Machine Rules for `claude-worker`

Repo: `blackden/xray-16` (`main`, fork of `OpenXRay/xray-16`). Keep all changes inside the assigned Issue corridor.

## 1. Architecture: Strict 5-Layer Unidirectional DAG
Dependencies may ONLY point downward (`L4 -> L3 -> L2 -> L1 -> L0`). Zero lateral or upward includes.

- **L0 (`core`, `vfs`, `math`, `cdb`, `materials`)**: Zero upward dependencies (`L1..L4`). No `Externals/imgui` or `xrAPI`.
- **L1 (`platform`: `macos/`, `linux/`, `null/` + `SDL3`)**: Depends only on L0 + `SDL3`. No L2..L4 includes.
- **L2 (`audio`, `render`, `physics`, `scripting`, `ui_core`, `devtools`)**: Independent peer services. Depend ONLY on L0 (and `L1` interfaces where contracted). **Forbidden:** peer-to-peer includes (`audio <-> render`, `ui_core -> audio`, etc.) or upward includes (`L2 -> L3/L4`).
- **L3 (`engine`: main loop, event bus, `EngineContext`, 3-layer shutdown + watchdog)**: Orchestrates L0–L2 via interfaces (`EngineContext`). No `L4` includes.
- **L4 (`game/cop`)**: Outer boundary locked to `EngineContext` + public L0–L3 `include/<module>/` headers. **Forbidden:** `#include` into L0–L3 private `src/`, direct `GEnv`/`Device`/`Engine` bypasses.

### Hard Structural Bans
- **NEVER** create or commit `notes/`, `.claude/agents/`, `STATUS.md`, raw compiler/IWYU dumps, or temporary session diaries.
- **NEVER** reintroduce deleted platforms/modules (`Win32`, `DirectX`, `R1..R4`, `Android`, `WebGL2`, `FreeBSD`, `GameSpy`, `xrGameSpy`, `Editors`, `SoC`/`CS` runtime mode branches).
- **Static single-binary rule:** All internal modules are CMake `STATIC` libraries (`PUBLIC` vs `PRIVATE` header boundaries enforced); do not add `dlopen` plugin loading or `*_API` DLL export macros.
- **Documentation budget:** `AGENTS.md <= 150` lines; `docs/modules/<module>.md <= 150` lines; `docs/adr/NNNN-*.md <= 1` page. Update `docs/modules/<module>.md` in the same PR when a module's contract changes.

## 2. Mandatory `xr-dev` Rails
Once `xr-dev` (`tools-rs/`) is built, **ALL** build/test/ratchet/graph operations MUST go through `xr-dev`:

```bash
xr-dev graph <module>                                   # 1. Inspect CMake links, root src/, #includes, singletons
# ... edit ONLY files inside your assigned module corridor ...
xr-dev build linux-headless-debug --jobs 2 --errors-only  # 2. Build (cap --jobs 2 on forge)
xr-dev test                                             # 3. Run CTest suite
xr-dev check                                            # 4. Run 4-metric ratchet, .clang-format & doc budget
xr-dev check --fix-format --paths <dir>                 # 4a. Scoped format fix (or --staged; 25-file ceiling)
xr-dev diff                                             # 5. Compare Debug vs Release (-O3) differential oracle
xr-dev pak verify res/gamedata --allowlist scripts/qa/pak_legacy_allowlist.json  # 6. Content tree gate (<= 4 ceiling)
xr-dev graph --scope-check origin/main                  # 7. Verify zero out-of-scope file drift
```

### Forbidden Commands & History Rules for `claude-worker`
- **BANNED** once `xr-dev` is active: raw `cmake`, `ctest`, `clang-format` invocations, or ad-hoc `grep`/`python` ratchet/dependency scripts. Use `xr-dev build|test|check|graph|diff|pak`.
- **Non-rewritable git history:** `git commit --amend` on published commits, `git push --force`, and `git push --force-with-lease` are **strictly forbidden** (fix forward with a new commit or `git revert <squash-sha>`).
- **Scoped formatting & allowlist ceilings:** Always pass `--paths <prefix>` or `--staged` to `xr-dev check --fix-format` (`25`-file ceiling; bulk formatting requires `--allow-bulk-format` in an isolated `style:` PR). `scripts/qa/pak_legacy_allowlist.json` is locked at `<= 4` entries and verified by `xr-dev check`.
- **STRICTLY FORBIDDEN** for `claude-worker`:
  - `xr-dev air15`, `xr-dev mac`, `xr-dev hal` (they SSH to remote hosts; reserved for Owner & Tech Lead only)
  - `git push` (any form, including `--force` and `--force-with-lease`)
  - `sudo`, `rm -rf`, SSH to remote hosts, reading `.env` or secrets
  - Self-accepting changes without Lead diff inspection + fresh `reviewer`

## 3. Build, Concurrency & Fork Safety (`forge`)
- **Presets (`CMakePresets.json`):** `linux-headless-debug`, `linux-asan-ubsan`, `linux-ubsan-opt`, `linux-tsan`, `linux-release`, `macos-arm64-debug`, `macos-arm64-release`, `macos-arm64-tracy`.
- **Resource cap on `forge` (4 vCPU / 7.6 GiB RAM):** While `hal9000` is online, do **NOT** run full Linux C++ builds on `forge` (avoids CPU/swap starvation). Run only `xr-dev check`, `xr-dev graph`, `xr-dev pak verify`, or targeted single-module builds (`--target <mod> --jobs 2`) on `forge`, sharing `CCACHE_DIR` (`$HOME/.cache/ccache`).
- **Remote Linux runner `hal9000` (WSL2, 12 threads; Lead/Owner only):** Run all full `linux-headless-debug`, `linux-asan-ubsan`, `linux-ubsan-opt`, `linux-tsan`, `CTest`, and differential oracle suites on `hal9000` via `xr-dev hal status|sync|build|test|diff|xr-golden` (`--host`, else `$XR_DEV_HAL_HOST`, else `hal`; `--jobs` default 10, clang 19 in `/usr/local/bin`, per-preset dir `~/build/openxray-<preset>`). GitHub Actions runs `Fast Checks` on PRs and heavy `Linux C++ Build & Tests` nightly (`schedule`) / manual (`workflow_dispatch`).
- **Mandatory sanitizer & Metal validation gates (Lead/Owner only):** Before merging any PR touching C++, `Externals/`, or `tests/`, `xr-dev hal test --asan --all` MUST pass with `llvm-symbolizer` fail-closed (`UBSAN_SYMBOLIZER_PATH`/`ASAN_SYMBOLIZER_PATH` required; exits `EXIT_PREREQ` if missing). macOS Level B/C `xr-dev mac verify` runs with `MTL_DEBUG_LAYER=1` and `METAL_DEVICE_WRAPPER_TYPE=1` enabled by default (`--no-metal-validation` opt-out only for explicit benchmarks).
- **1-to-1 Regression Rule:** Every `fix` commit/PR MUST add a deterministic regression test (`CTest`, Rust unit test, or `xr-dev` check) reproducing the fixed bug class (`WORKFLOW.md §7.4`).
- **Per-module hygiene:** Rebuilt L0–L3 modules must compile with `C++20` and `-Wall -Wextra -Werror` and have zero `${XRAY_SOURCE_DIR}/src` / `${CMAKE_SOURCE_DIR}/src` root includes.
- **Fork-safe PRs & branches:** Branch format `m<milestone>/<issue>-<slug>`. Conventional Commits (`<type>(<module>): <summary> (#NN)`). PRs (created by Lead/Owner only) MUST explicitly target the fork:
  `gh pr create -R blackden/xray-16 -B main`
