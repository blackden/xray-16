# LibreMagicka Adoption Brief — Studio Engineering Standard

**Target Repository:** `/home/claude/fedorov_tech/games/libremagicka` (`ragnar/libremagicka`, `main`)
**Architecture:** Hybrid **C# / .NET 10** (`9`-project `.csproj` DAG + `FNA`) over **native C/C++** (`FNA3D`, `FAudio`, `MojoShader`, `SDL3`)
**Control Plane:** `./tools/omx-dev` (Python 3 stdlib CLI) + `tools/ratchet_baseline.json` + Gitea Project #6

---

## 1. Ten-Pillar Mapping to `libremagicka`

| Pillar | Managed Core (`C# / .NET 10`) | Native Layer (`C/C++`: `FNA3D`, `FAudio`, `SDL3`) |
|---|---|---|
| **1. Compiler Shield & Analyzers** | Enable Roslyn analyzers + warning-as-error gates on `src/**/*.cs`; maintain `0` `NotImplementedException` and `<= 500` LOC per file via `omx-dev check`. | Compile native patches/builds (`native/`, `tools/build_*_macos.sh`) with `-Wall -Wextra` and explicit `-fno-strict-aliasing` only on upstream C code; run `ASan + UBSan (-O2)` on native harness tests. |
| **2. Test Pyramid & 24h Quarantine** | Deterministic `60 Hz` fixed-step simulation in `OpenMagicka.Tests`; `omx-dev test` under `SDL_AUDIO_DRIVER=dummy` / `SDL_VIDEO_DRIVER=dummy`. Quarantine flaky tests within 24h via `[Trait("Category","Flaky")]` + Gitea `type:fix` Issue. | Isolate native audio/shader smoke checks from OS window/audio flakiness; tag unstable hardware-only checks outside default CI gate. |
| **3. Determinism & Differential Oracle** | Run `[GameContentFact]` headless simulation (`LevelPlay.Tick`) comparing `Debug` vs `Release` on `hal9000` (`MAGICKA_DIR`) and `x86_64` vs `arm64` (`air13`) within `<= 1e-5` float delta. | Verify `FNA3D` Metal vs `OpenGL` (`FNA3D_FORCE_DRIVER=OpenGL`) shader/render parity via `--render-oracle` (`RenderOracleProbe`). |
| **4. Fuzzing Parsers** | Add byte-mutation property/fuzz targets for `.xnb`, `.xml`, `.xwb`/`.xsb`, and `.lvl` readers in `OpenMagicka.Content` using safe `Span<byte>` bounds checking. | Fuzz any custom C/C++ native loader or patch shims with `libFuzzer` (`-fsanitize=fuzzer,address,undefined`) on `hal9000`. |
| **5. Data & Save Governance** | Run `OpenMagicka.Tools` (`omx check`) across Steam `v1.10.4.2` content on `hal9000`; lock a read-only save/profile regression corpus outside Git. | Validate native asset pipeline outputs (`native/osx-arm64/*.dylib`) for valid Mach-O slices, `@rpath`, and `codesign` integrity. |
| **6. Headless QA & Soak** | Expand Stage 0 `AudioLifecycleOracleTests` (355 cues, RMS + `StopTail`, `wc_s1..wc_s4`) and headless `LevelPlay.Tick` combat/trigger bots; track GC/RSS over 30-min soak runs. | Assert zero `FAudio` / `FNA3D` stderr errors and zero unmanaged memory growth under headless `SDL_AUDIO_DRIVER=dummy` soak runs. |
| **7. Perceptual Visual Diff (`FLIP`)** | Capture deterministic scene frames on `air13` (`omx-dev air13 verify-render --strict`) and compare Metal vs `OpenGL` with `FLIP` / `SSIM` heatmaps. | Validate HiDPI (`FNA_GRAPHICS_ENABLE_HIGHDPI=1`) and `ParticlePass` vertex formats without manual pixel-peeping. |
| **8. Budget Ratchets & Bisect** | Extend `tools/ratchet_baseline.json` (`max_cs_loc: 500`, `dag_violations: 0`, `engine_cross_subsystem_usings`) with frame `p95` and RSS ceilings; run `git bisect run` on `hal9000`. | Track `.dylib` binary footprint and native compile times; prevent accidental debug symbols bloat inside release bundles. |
| **9. Crash Symbolication & FlightRecorder** | Add an allocation-free ring buffer (`64` engine/spell/audio/scene events) flushed on unhandled exception into `.omx-dev-logs/` / crash report. | Archive `.dSYM` bundles alongside `native/osx-arm64/*.dylib` builds (`dsymutil`) and verify UUID match without shipping `.dSYM` to users. |
| **10. Policies & Feature Flags** | Gate long-lived features (co-op netcode, 120 Hz interpolation, new shaders) behind default-off runtime flags; enforce 1-to-1 regression rule and Blameless 5-Whys -> mechanical `omx-dev check` ban. | Keep upstream `FNA`/`FNA3D`/`FAudio` forks clean: patch strictly via `native/patches/` behind explicit build toggles. |

---

## 2. Worktree, Swarm Roles & Budget Adaptation

### 2.1 `omx-dev worktree` Rail (Replacing `workspace:"share"`)
- **Problem:** Outer workspace `.gitignore` excludes `games/*`, so `swarm{workspace:"share"}` produces checkouts missing `libremagicka`.
- **Standard Rail:** Add `./tools/omx-dev worktree add <slug> [--branch m<X>/<NN>-<slug>]` and `clean` to:
  1. Create an isolated git worktree under `/home/claude/fedorov_tech/games/.worktrees/omx-<slug>`.
  2. Hydrate `lib/FNA`, its 6 nested submodules (`FAudio`, `FNA3D`, `SDL2-CS`, `SDL3-CS`, `Theorafile`, `dav1dfile`), and `MojoShader` offline via `--reference` from the primary checkout (`-c protocol.file.allow=always`).
  3. Hard-link `lib/fnalibs` via `cp -al` (never symlinks, ensuring `.NET` assembly probing resolves cleanly).
  4. Enforce `-m:4` MSBuild cap and `DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1` on `forge` and `hal9000` (`ext4` only).

### 2.2 Swarm Role Mapping
| Studio Role | `libremagicka` Actor | Allowed `omx-dev` Commands | Hard Restrictions |
|---|---|---|---|
| **Product Owner** | `ragnar` | All | Final `gate:air13`, `gate:adr`, `gate:milestone` sign-off |
| **Tech Lead / Coordinator** | Orchestrator | `check`, `build`, `test`, `scope-check`, `worktree`, `hal`, `air13`, non-force `git push` | Cannot bypass `gate:air13`/`gate:adr`/`gate:milestone` |
| **Junior Swarm Workers** | `executor`, `docs`, `verifier` | `check`, `build`, `test`, `scope-check` (in assigned `.worktrees/` only) | **NEVER** run `omx-dev hal`, `omx-dev air13`, SSH, `git push`, `sudo`, `rm -rf`, or self-accept |

### 2.3 `docs/WAVES.md` & Documentation Budget
- Preserve existing `omx-dev check` budgets: `PLAN.md <= 180`, `ROADMAP.md <= 180`, `AGENTS.md <= 100`, `docs/modules/*.md <= 150`, `src/**/*.cs <= 500` LOC.
- Add `docs/WAVES.md` (`<= 120` lines) as a concise wave-execution manifest (Issue IDs, disjoint `--allow` path prefixes, dependencies, gate labels) enabling one-line `/teamwork [skip-interview]` wave launches without reintroducing banned `STATUS.md` diaries.
- Retain `docs/SWARM_ONBOARDING.md` Stage 0 (`RED` auto-oracle before fix) and `Zero-Human-QA` rule.

---

## 3. Idle-Repo Pre-Execution Gate (Mandatory Before S10)

Before Wave B Slice **S10** writes any file to `/home/claude/fedorov_tech/games/libremagicka`, the orchestrator `MUST` verify and record all four conditions:
1. **No Active Swarm:** Confirm the `libremagicka` coordinator session is idle with zero running `executor`/`verifier` subagents.
2. **Clean Git State:** `git -C /home/claude/fedorov_tech/games/libremagicka status --porcelain` is empty on `main` and no stale `.worktrees/omx-*` or `m*-*` worktrees remain.
3. **No Running Build/Test Processes:** `ps` / `pgrep` shows zero active `dotnet`, `omx-dev`, or `msbuild` tasks targeting `libremagicka`.
4. **Target Host Cleanliness:** If any condition fails, S10 `MUST` stop immediately and report a blocker to the Owner (`no-silent-fallbacks`).
