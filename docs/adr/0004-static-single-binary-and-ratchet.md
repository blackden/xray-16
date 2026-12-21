# ADR-0004: Static Single-Binary Linking and Architecture Ratchet

- **Status:** Accepted
- **Date:** 2026-12-21

## Context
Legacy X-Ray builds 10+ shared libraries (`xrCore`, `xrEngine`, `xrSound`, `xrGame`, etc.) loaded via `dlopen` and guarded by `*_API` DLL import/export macros, creating `@rpath`/signing fragility inside macOS `.app` bundles and obscuring module boundaries behind `${XRAY_SOURCE_DIR}/src` root includes. Documentation conventions alone historically failed to stop architectural drift.

## Decision
1. **Static Modules, Single Binary (`M1.5`):** Lock `BUILD_SHARED_LIBS=OFF`, convert all internal modules to CMake `STATIC` libraries enforcing `PUBLIC` vs `PRIVATE` `target_include_directories`, strip `dlopen` module loading and `*_API` export macros, and link into one executable.
2. **Automated 4-Metric Ratchet (`xr-dev check`):** Track monotonic ceilings in `tools/ratchet_baseline.json` on every local commit and CI run:
   - `root_src_include_targets` (`${XRAY_SOURCE_DIR}/src` and `${CMAKE_SOURCE_DIR}/src`) -> target `0`
   - `forbidden_layer_includes` (upward/lateral L0–L4 violations) -> target `0`
   - `global_singleton_refs_l0_l3` (`GEnv`, `Device`, `Engine`, `pInput`, `Console`, `g_pGameLevel`) -> target `0`
   - `legacy_platform_macros` (`XR_PLATFORM_WINDOWS`, `USE_DX11`, `*_API`, `SoC`/`CS` mode flags) -> target `0`
3. **Budget & Style Gates:** Enforce `.clang-format` on changed files (with `.git-blame-ignore-revs` for bulk reformats) and enforce doc limits (`AGENTS.md <= 150`, `docs/modules/*.md <= 150`, zero `notes/`).

## Consequences
- **Gains:** Eliminates macOS `.app` dylib signing/@rpath pain, turns the CMake/C++ compiler into a hard boundary enforcer once root `src/` includes are removed, and prevents architectural regressions mechanically.
- **Trade-offs:** Slightly larger final link step on full builds (mitigated by `lld` on Linux and `ccache`); contributors must update module passports and respect ratchet ceilings on every PR.
- **6-Month Maintenance Cost:** Low — `xr-dev` (`tools-rs/`) is <3,000 LOC Rust and enforces all gates in ~50–200 ms.
