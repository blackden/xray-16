# ADR-0005: Layered Studio QA Shield & Policy Enforcement

- **Status:** Accepted
- **Date:** 2026-12-25

## Context
Following `M4` (`v1.0.1`), `openxray` enforces a strict 5-layer DAG (`L4 -> L3 -> L2 -> L1 -> L0`), zero architectural ratchet baseline, and 26 `L0–L3` `CTest` suites. However, post-release failure analysis (notably `-O3` strict-aliasing UB in `Fbox3::Pick2` breaking Skadovsk door raycasts) and a studio infrastructure audit identified structural verification gaps ahead of `M5.A (SDL_GPU)`:
1. Global `-Wno-strict-aliasing` masks aliasing UB across `L0–L3`, while legacy `OPCODE`/`LevelStructure.hpp` rely on type-punning and unaligned pointer casts.
2. Release builds strip crash handlers (`SIGSEGV`) and lack `.dSYM` symbol archives and pre-crash ring telemetry (`FlightRecorder`).
3. No automated differential oracle exists between `Debug (-O0)` and `Release (-O3)` (`x86_64`/`ARM64`), nor automated `.ltx`/`.xml`/`.script`/`.scop` validation, fuzzing, `TSan`, headless `L4` QA bots, or perceptual render diffing (`FLIP`).
4. Workflow rules lack mechanical flaky-test quarantine, `cvar` feature-flag discipline for multi-session work, and 1-to-1 regression requirements.

## Decision
Adopt a three-wave **Studio QA Shield** codified in `docs/standards/STUDIO_ENGINEERING_STANDARD.md` (with `docs/standards/LIBREMAGICKA_ADOPTION_BRIEF.md` for cross-project alignment) and enforce core process policies in `WORKFLOW.md` and `AGENTS.md`:
1. **Wave A (Compiler & Diagnostic Shield):** Remove `-Wno-strict-aliasing` from `L0–L3` while isolating `-fno-strict-aliasing` to legacy `xrOPCODE`/`xrODE`/`xrGame`; add `linux-ubsan-opt` (`-O2`) and `linux-tsan` presets; add lock-free `FlightRecorder` + Release `SIGSEGV` + `.dSYM` archiving; deploy `xr-dev diff` / `xr-dev hal diff` (`Debug` vs `-O3` differential oracle) and `xr-dev pak verify` + save corpus verification.
2. **Wave B (Runtime, Render & Concurrency Shield):** Add headless `L4` QA bot (`xr-dev hal qa`), perceptual `NVIDIA FLIP` + `SSIM` visual diff (`xr-dev mac verify --max-flip`), `libFuzzer` parser harnesses (`linux-fuzzer`), `TSan` validation, and `flaky` test quarantine (`--include-flaky`).
3. **Wave C (Budget Ratchets & Bisect):** Extend `tools/ratchet_baseline.json` with frame-time/`RSS` budgets and automated `git bisect run`.
4. **Process & `cvar` Feature Flags:** Require 1-to-1 regression checks on every `fix`, 24-hour `flaky` test quarantine, Blameless 5-Whys -> mechanical `xr-dev` checks, and incremental landing of long-lived features (such as `SDL_GPU`) behind default-off `cvar` feature flags on `main`.

## Consequences
- **Gains:** Eliminates entire UB/aliasing/data-race bug classes before manual testing, turns Release crashes into actionable line-level traces, enables autonomous verification of `M5.A (SDL_GPU)` via `FLIP` and headless `L4` bots, and shares one portable standard across `openxray` and `libremagicka`.
- **Trade-offs:** Adds CI compute time on `hal9000` (kept off `forge` via Wave A/B host rules), requires deterministic test discipline (`fixed_dt`, `cvar` flags), and requires Owner sign-off (`gate:adr`) to ratify policy updates.
- **6-Month Maintenance Cost:** Low — Wave A/B checks integrate into the single `xr-dev` Rust CLI and standard CMake presets/workflows without introducing external test frameworks or daemon services.
