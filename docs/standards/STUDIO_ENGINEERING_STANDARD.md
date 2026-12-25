# Studio Engineering Standard — 10-Pillar Correctness & QA Shield

**Scope:** Engine-agnostic correctness, verification, and reliability standard across studio game and engine projects.
**Normative Keywords (`RFC 2119`):** `MUST`, `MUST NOT`, `SHOULD`, `MAY` carry binding compliance requirements.
**Phased Rollout:** Pillars deploy in three incremental waves so automated proof scales ahead of complexity without stalling delivery:
- **Wave A (Compiler & Diagnostic Shield):** strict-aliasing isolation, `-O2` UBSan, `Debug` vs `-O3` differential oracle, symbol archiving + `FlightRecorder`, offline content & save-corpus checks.
- **Wave B (Runtime, Render & Concurrency Shield):** headless `L4` QA bots, perceptual `FLIP`/`SSIM` diffs, `libFuzzer` parser harnesses, `TSan`, and 24-hour flaky-test quarantine.
- **Wave C (Budget Ratchets & Bisect):** frame-time/`RSS`/build-time ratchets and automated `git bisect run`.

| Pillar | Primary Bug Class Prevented | Mandatory Gate / Artifact | Rollout |
|---|---|---|---|
| **1. Compiler Shield & Sanitizers** | Optimizer aliasing UB, unaligned shifts, data races | `-Wall -Wextra -Werror`, `UBSan -O2`, `TSan`, diff static analysis | Wave A/B |
| **2. Test Pyramid & 24h Quarantine** | Non-deterministic timing noise eroding CI trust | `fixed_dt`, `flaky` label + 24h SLA, 1-to-1 regression rule | Wave A/B |
| **3. Differential Oracle & Replay** | `Debug` vs `-O3` or `x86_64` vs `ARM64` divergence | Deterministic JSON probe (`<= 1e-5` float tolerance) | Wave A |
| **4. Coverage-Guided Fuzzing** | Malformed archive/config/save crashes & hangs | `libFuzzer` harnesses + `< 4 KiB` seed & regression corpus | Wave B |
| **5. Data & Save Governance** | Broken `.ltx`/`.xml`/scripts, broken save compatibility | Offline validator + immutable multi-version save corpus | Wave A |
| **6. Session Puppeteer & Soak** | Gameplay interaction/AI/memory-leak regressions | Headless scenario bots + clean-log oracle + `RSS` soak | Wave B |
| **7. Perceptual Visual Diff & HIL** | Shader, gamma, alpha, or HiDPI backend regressions | Deterministic bookmarks + `FLIP` / `SSIM` heatmaps + HIL | Wave B |
| **8. Budget Ratchets & Bisect** | Silent frame-time, `RSS`, or binary-size creep | Monotonic baseline limits + automated `git bisect run` | Wave C |
| **9. Symbols & FlightRecorder** | Unsymbolicated release crashes without pre-crash state | Archived `.dSYM`/`DWARF` + lock-free 64-slot ring buffer | Wave A |
| **10. Policies & `cvar` Feature Flags** | Long-lived branch rot & repeated escaped defect classes | `cvar` kill switches + Blameless 5-Whys -> mechanical ban | Wave A |

---

## 1. Compiler Shield, Sanitizer Spectrum & Design by Contract

1. **Strict Aliasing Isolation:** Unmigrated legacy modules or third-party C libraries `MAY` retain `-fno-strict-aliasing` explicitly per target. Clean core and engine layers `MUST NOT` suppress `-Wstrict-aliasing` and `MUST` use `std::bit_cast` or `std::memcpy` for type punning and unaligned reads.
2. **Zero-Warning Core:** Clean engine modules `MUST` compile under `C++20` (or target language equivalent) with `-Wall -Wextra -Werror`.
3. **Four-Lane Sanitizer Spectrum:** Automated Linux/CI runners `MUST` exercise:
   - `ASan + UBSan` (`Debug`) for heap/stack memory safety and undefined behavior;
   - `UBSan` under `-O2` with `-fno-sanitize-recover=undefined` to trap optimizer-exposed alignment, shift, and signed-overflow UB;
   - `TSan` (`-fsanitize=thread`) across audio, asset streaming, and window/event threads (forcing standard allocators where custom arenas lack TSan hooks);
   - Diff-scoped static analysis (`clang-tidy` or equivalent language analyzers) on changed PR hunks prior to merge.
4. **Explicit Contract Boundaries:**
   - **Internal Invariants (`R_ASSERT`):** Impossible internal states abort in tests and emit full diagnostic logs.
   - **Debug Assumptions (`VERIFY`):** Checked continuously during development and sanitizer runs.
   - **External Boundaries:** File, savegame, config, mod, and network parsers `MUST` validate untrusted bytes and return explicit structured errors without crashing.

## 2. Game Test Pyramid & 24-Hour Flaky Quarantine

1. **Deterministic Simulation Harness:** Physics, AI, and gameplay tests `MUST` execute with a fixed timestep (`fixed_dt`) and fixed PRNG `seed`; reading wall-clock OS time (`system_clock` / `steady_clock`) inside simulation logic under test is `FORBIDDEN`.
2. **Three-Tier Execution Pyramid:**
   - **Tier 1 (Unit, `L0–L2`):** Fast deterministic module tests (`< 10s` full suite).
   - **Tier 2 (Headless Scenarios, `L3–L4`):** Scriptable headless level/gameplay scenarios (`1–5s` each).
   - **Tier 3 (Hardware-in-the-Loop):** Targeted live runs on reference desktop/laptop hardware.
3. **1-to-1 Regression Rule:** Every `fix` PR `MUST` add a deterministic regression test or automated validator check reproducing the fixed failure mode (`RED -> FIX -> GREEN`).
4. **24-Hour Flaky Quarantine:** Any test yielding non-deterministic pass/fail outcomes on an unchanged commit `MUST` be fixed or moved into `flaky` quarantine (paired with a tracking `bug` Issue) within **24 hours**. Unquarantined flaky tests in the `main` merge gate are `FORBIDDEN`.

## 3. Determinism, Record-Replay & Differential Oracle

1. **Differential Oracle:** Critical math, raycast/collision, navmesh, and rigid-body physics kernels `MUST` run through a deterministic probe comparing `Debug (-O0)` against `Release (-O3)` (and cross-architecture builds such as `x86_64` vs `ARM64`).
2. **Comparison Contract:** Version, seed, case IDs, and all integer/boolean fields `MUST` match bit-for-bit; floating-point vectors `MUST` remain finite and within tolerance (default `|a - b| <= 1e-5`). Checksums (`crc32`) serve diagnostic triage when cross-ISA rounding differs within tolerance.
3. **Lightweight Record-Replay:** Gameplay bug reproduction `SHOULD` record initial save/state plus tick-stamped input streams (`10–50 KiB`) rather than video, enabling one-command replay under `ASan + UBSan`.

## 4. Coverage-Guided Fuzzing

1. **Parser Harnesses:** Binary and text parsers exposed to untrusted input (archives, `.ltx`/INI configs, XML localization, savegames, meshes/navmeshes) `MUST` provide minimal `LLVMFuzzerTestOneInput` targets built with `-fsanitize=fuzzer,address,undefined`.
2. **Seed & Regression Corpus:** Each fuzzer `MUST` ship a compact valid seed corpus (`< 4 KiB` per sample). Every crash, OOM, or hang found during scheduled fuzz runs `MUST` be minimized and promoted permanently into the standard `CTest` regression suite.

## 5. Data Validation & Save Governance

1. **Offline Content Validation:** Fast CI checks `MUST` validate game content trees before runtime launch: config section pairing and duplicate detection, XML tag balance and encoding (`UTF-8`/legacy codepages), unique localization string IDs, and script syntax verification.
2. **Immutable Save Corpus:** A read-only corpus of reference savegames spanning released versions and official content overlays `MUST` be validated against header invariants and load/binder integrity on every engine/script release candidate.

## 6. Session Puppeteer & Soak Bots

1. **Headless Scripted QA:** Core gameplay loops (level load, doors/interactables, NPC dialog/trade, raycast combat, save/load roundtrips) `MUST` be exercisable via deterministic headless scenarios emitting structured pass/fail markers (`START`, `ASSERT_OK`, `FAIL`, `DONE`).
2. **Clean-Log Oracle & Soak:** Automated bot and 30–60 minute soak sessions `MUST` fail immediately on script errors, fatal logs, assertion hits, or monotonic growth in process `RSS` and open file descriptors.

## 7. Perceptual Visual Diff (`FLIP` / `SSIM`) & HIL

1. **Deterministic Camera Bookmarks:** Golden visual scenes `MUST` lock camera transforms, time-of-day, weather, and particle simulation state prior to capture.
2. **Perceptual Evaluation:** Renderer backend migrations or shader edits `MUST` compare candidate frames against reference frames using perceptual metrics (`NVIDIA FLIP` and `SSIM`), producing reference, candidate, and heatmap artifacts enforced against `--max-flip` thresholds.
3. **Hardware-in-the-Loop (HIL):** Reference hardware runs verify live display output, audio routing, lid/sleep-wake recovery, and zero GPU driver errors.

## 8. Resource Budget Ratchets & Automated `git bisect`

1. **Quantitative Baselines:** Repositories `SHOULD` enforce monotonic baselines for architectural coupling metrics, frame-time percentiles (`p50`/`p95`/`p99`), peak `RSS`/`VRAM`, binary footprint, and incremental module compile time.
2. **Automated Bisect:** Unapproved budget regressions exceeding tolerances `MUST` block release sign-off and trigger automated `git bisect run` against cached builds to pinpoint the offending commit in $O(\log N)$ steps.

## 9. Out-of-Process Crash Symbolication & FlightRecorder

1. **Decoupled Symbol Archives:** Release pipelines `MUST` generate, UUID-verify, and archive debug symbol packages (`.dSYM` / `DWARF` / `PDB`) with source-line tables, while excluding symbol archives from end-user installers.
2. **Lock-Free FlightRecorder:** Core runtime `MUST` embed a fixed-size, zero-allocation, lock-free static ring buffer recording recent engine init, level load, asset, script, event-bus, save, and shutdown events.
3. **Signal-Safe Crash Flush:** Release builds `MUST` retain `SIGSEGV`/`SIGABRT`/`SIGILL`/`SIGFPE` handlers that guard against re-entrancy, flush `FlightRecorder` directly via async-signal-safe I/O before touching heap allocators or locks, and append the ring dump to crash logs.

## 10. Hermetic Toolchains, Feature Flags, Blameless 5-Whys & Acceptance

1. **Hermetic Builds:** Compilers, SDKs, and build tools `MUST` be version-pinned across local runners and CI pipelines.
2. **Feature Flags (`cvar`):** Multi-session features and backend migrations (e.g., `SDL_GPU`) `MUST` integrate incrementally into `main` behind default-off runtime console variables (`cvar`) / kill switches, preventing divergent branch rot.
3. **Blameless 5-Whys -> Mechanical Ban:** Every escaped defect `MUST` produce two recorded artifacts in the PR or Issue thread:
   - **5-Whys Root Cause:** Trace the failure chain to the missing compiler flag, sanitizer, oracle, or validator gate (never blame an actor).
   - **Mechanical Ban:** Add a new automated check in CLI tooling, CMake, CI, or tests blocking that entire bug class permanently.
4. **Machine-Verifiable Acceptance:** Autonomous agents operate exclusively against machine-verifiable exit gates; human owners are invoked only for sensory perception (visual/audio/feel), architectural decisions (`ADR`), or privileged host operations.

### Minimum Sanitizer & Gate Matrix

| Gate | Trigger | Required Exit Criteria |
|---|---|---|
| **Fast Check (`< 30s`)** | Every local commit / PR | Ratchet `0`, format clean, doc budgets within limits, offline content validator `0` |
| **Sanitizer & Oracle (`< 5m`)** | Every PR (`hal9000` / CI) | `ASan+UBSan`, `UBSan -O2`, `TSan`, `Debug` vs `-O3` oracle `0` mismatches |
| **Nightly & HIL** | Nightly schedule / Release | `libFuzzer` corpus, headless QA + 30–60m soak, `FLIP`/`SSIM`, `.dSYM` UUID match |
