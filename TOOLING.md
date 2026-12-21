# Modular X-Ray Engine — Agent Tooling & Guardrails Specification

**Companion Documents:** `PLAN.md`, `ROADMAP.md`, `WORKFLOW.md`
**Core Principle:** Agents must operate on **narrow, deterministic rails**, never ad-hoc shell improvisation. Constraining tool surfaces prevents context drift, cuts token waste, and guarantees identical execution across developers, `Antigravity` (Tech Lead), `claude-worker`, and GitHub Actions CI.

---

## 1. Tooling Boundary: What Already Exists vs. What We Build

Do **not** duplicate general-purpose `forge` infrastructure. Build only the narrow domain rails specific to C++/CMake/X-Ray/macOS:

| Concern | Tool Layer | Status | Who Uses It |
|---|---|---|---|
| Generic code reading, regex/AST search, config queries | `agent-exec` (`code_outline`, `code_search`, `data_query`, `docs_search`, `code_eval`, `exec_run`) | **Already exists on `forge`** | Tech Lead |
| Code implementation & fresh-context diff audit | `claude-worker` (`scout`, `executor`, `reviewer`) | **Already exists on `forge`** | Tech Lead (delegation) |
| GitHub Projects Kanban, Issues, PRs | `gh` CLI (installed in `M0.1`) | **Standard CLI** | Owner & Tech Lead |
| **X-Ray C++/CMake build, test, ratchet, dependency graph, `.db`/`.ltx` assets, `air15` bridge** | **`xr-dev` (`tools-rs/`)** — single project CLI | **Build Just-in-Time (`M0`–`M4`)** | All actors (with role restrictions below) |

### Why a Single Rust CLI (`xr-dev`) Instead of a New Custom MCP Server?
1. **Universal surface:** Works identically for the Owner in a terminal, Tech Lead via `agent-exec` (`exec_run`), `claude-worker` (`executor` & `reviewer`), and GitHub Actions CI. (A custom MCP server cannot be called directly by CI or `claude-worker`.)
2. **Zero daemon maintenance:** One compiled binary with `--json` output and deterministic exit codes (`0 = pass`, `1 = check/build failure`, `2 = usage/policy error`).
3. **Future-proof:** If an MCP wrapper (`xray-mcp`) is ever desired later, it becomes a thin ~50-line adapter over `xr-dev --json`.

---

## 2. The 6 Narrow Rails of `xr-dev` (`tools-rs/`)

All domain actions route through **six subcommands**. Raw `cmake`, `ctest`, `clang-format`, ad-hoc Python dependency greps, and ad-hoc `rsync`/`ssh` scripts are **forbidden** for agents once `xr-dev` is active.

| # | Command | Built In | Role Access | What Improvisation It Eliminates |
|---|---|---|---|---|
| **1** | `xr-dev build <preset> [--target <mod>] [--jobs <N>] [--errors-only]` | **M0.4 / M0.6** | Owner, Lead, `claude-worker`, CI | Stops agents from inventing random `cmake -B` flags, forgetting `Ninja`/`lld`/`ccache`/`XRAY_CXX_LIB=libstdc++` (Linux), OOMing 4-vCPU / 7.6-GiB `forge` during parallel worktree builds (cap `--jobs 2`, shared `CCACHE_DIR`), or dumping 5,000 lines of compiler noise into context. Returns **at most 25 real diagnostics** (`file:line:col: error`) + build time. |
| **2** | `xr-dev test [module \| --all \| --asan \| --headless]` | **M0.6** | Owner, Lead, `claude-worker`, CI | Runs `CTest` from the exact preset build dir with compact failure excerpts (`--output-on-failure`) and JSON summary (`passed`, `failed`, `duration_ms`). |
| **3** | `xr-dev check [--fix-format] [--update-baseline]` | **M0.6** | Owner, Lead, `claude-worker`, CI | **Unified Quality Gate (~50–200 ms via `rayon`):** checks all 4 architecture ratchet metrics against `tools/ratchet_baseline.json` (matching **both** `${XRAY_SOURCE_DIR}/src` and `${CMAKE_SOURCE_DIR}/src` for `root_src_include_targets`), `.clang-format` on changed files, documentation budget (no `notes/`, `AGENTS.md ≤ 150`, `docs/modules/*.md ≤ 150`), and dead header/doc references. |
| **4** | `xr-dev graph <module \| --cycles \| --singletons \| --scope-check>` | **M0.6** (+ `compile_commands` in **M2**) | Owner, Lead, `claude-worker` | **Anti-drift X-ray:** replaces 15 sloppy `grep` passes with an exact, instant dependency map of a module (CMake links, `${XRAY_SOURCE_DIR}/src` + `${CMAKE_SOURCE_DIR}/src` root-include check, `#include` violations, `GEnv`/`Device`/`Engine` refs). `--scope-check <base-ref>` verifies a PR touched **only** files inside the Issue's allowed module corridor. |
| **5** | `xr-dev pak <inspect \| unpack \| pack \| verify-ltx> ...` | **M2–M3** | Owner, Lead, `claude-worker`, CI | Deterministic Rust parser for `.db`/`.db0` archives (all trilogy versions), `.ltx` configs, CP1251/UTF-8 validation, and `~/Games/STALKER-CoP` + `res/gamedata/` integrity checks. Eliminates throwaway encoding-buggy scripts. |
| **6** | `xr-dev air15 <status \| sync \| build \| run-save <id> \| logs \| clean-check>` | **M0.4 / M2** | **Owner & Tech Lead ONLY** *(strictly forbidden for `claude-worker`)* | Locks macOS testing to **one** incremental directory (`~/build/openxray`, ~3–4 GB), enforces `-o ControlMaster=no` and `/opt/homebrew/bin` PATH, checks 256 GB SSD free space, launches a specific golden save (`1..5`), extracts filtered `openxray_ragnar.log` errors/FPS, and detects hung/TX-zombie processes. |

*(Companion binary in the same `tools-rs/` workspace, built in **M4**: `xr-launcher` — standalone end-user launcher for CoP and future CS/SoC trilogy selection.)*

---

## 3. Contract & Output Discipline (`--json`)

Every `xr-dev` subcommand supports `--json` (default for automated calls) and human-readable compact mode:

- **Bounded Output:** Never emit unbounded logs. Long compiler/runtime output is written to `.xr-dev-logs/<timestamp>-<cmd>.log` (gitignored) while stdout returns only structured summary + top 25 errors + log path.
- **Deterministic Exit Codes:**
  - `0` — Success / Gate Passed.
  - `1` — Build error, test failure, ratchet regression, or scope violation.
  - `2` — Invalid preset, forbidden command, missing prerequisite, or policy violation.
- **Example (`xr-dev graph xrSound --json`):**
  ```json
  {
    "module": "xrSound",
    "target_layer": "L2",
    "has_root_src_include": true,
    "cmake_links": ["xrCore", "xrMiscMath", "xrAPI", "xrCDB", "xrMaterialSystem"],
    "forbidden_includes": [
      {"file": "src/xrSound/SoundRender_Core.cpp", "line": 14, "target": "xrEngine/Environment.h", "rule": "L2->L3"}
    ],
    "singleton_refs": {"GEnv": 19, "Device": 7}
  }
  ```
  An agent starting a card runs this **once** and receives its exact checklist — zero wandering across unrelated folders.

---

## 4. Three-Layer Anti-Drift Enforcement (How Agents Stay in Lane)

Tools alone are ignored unless paired with explicit rails:

### Layer 1 — Machine Instructions (`AGENTS.md` ≤150 lines + Project Skill)
- `AGENTS.md` (read automatically by `claude-worker`) explicitly bans raw `cmake`/`ctest`/`clang-format`/`grep`-ratchet commands, lists the exact `xr-dev` commands allowed per task stage, enforces `--jobs 2` under concurrent worktrees on `forge` (4 vCPU / 7.6 GiB RAM), and mandates fork-safe PR creation (`gh pr create -R blackden/xray-16 -B main`).
- Optional lightweight project skill (`.agents/skills/xray-dev/SKILL.md`, ≤80 lines) documents the canonical 4-step loop for any agent touching the repo:
  1. `xr-dev graph <module>` (inspect exact boundary violations before editing)
  2. Edit only files inside the Issue's declared module corridor
  3. `xr-dev build linux-headless-debug --errors-only && xr-dev test <module> && xr-dev check`
  4. `xr-dev graph --scope-check origin/main` (verify zero out-of-scope file drift)

### Layer 2 — Scoped Task Briefs (GitHub Issues)
Every `Ready` Issue specifies:
- Allowed path prefix(es) (e.g., `src/audio/`, `tests/audio/`, `docs/modules/audio.md`)
- Exact baseline counts from `xr-dev graph <module>` that must reach `0`
- Explicit `Out of scope` list

### Layer 3 — Mechanical CI & Reviewer Rejection
- GitHub Actions runs `xr-dev check` on every PR: any ratchet increase, forbidden `#include`, missing format, oversized `AGENTS.md`, or `notes/` file fails CI immediately.
- Fresh-context `claude-worker reviewer` checks `git diff --stat` against the Issue's allowed paths and verifies the corresponding `docs/modules/<module>.md` passport was updated.

---

## 5. Just-in-Time Delivery Schedule (No Over-Engineering Upfront)

Build tools **only when the milestone actually needs them** (total tooling investment in M0: ~1–2 focused sessions):

| Milestone | Tooling Delivered |
|---|---|
| **M0.1** | `forge` system bootstrap (`cmake`, `ninja`, `clang`, `lld`, `clang-format`, `ccache`, `gh`, `rustup` + Linux `-dev` libs). |
| **M0.4** | `CMakePresets.json` + minimal `xr-dev build` and `xr-dev air15` (`status`, `sync`, `build`, `logs`). |
| **M0.6** | `xr-dev test`, `xr-dev check` (4-metric ratchet matching `${XRAY_SOURCE_DIR}/src` + `${CMAKE_SOURCE_DIR}/src`, format, doc budget), `xr-dev graph` (CMake + `#include` + singletons + `--scope-check`), `AGENTS.md` (≤150 lines), `.agents/skills/xray-dev/SKILL.md`, and `.github/workflows/ci.yml` with `dtolnay/rust-toolchain` + `Swatinem/rust-cache` (replacing the 4 legacy upstream workflows). |
| **M2.2–M2.5** | `xr-dev pak` (`inspect`, `unpack`, `pack`, `verify-ltx`), `xr-dev air15 run-save <1..5>`, optional `compile_commands.json` precision mode in `xr-dev graph`. |
| **M4.2** | `xr-launcher` (trilogy-ready user launcher in `tools-rs/`) + `xr-dev air15` soak integration. |

---

## 6. Guardrails Against Tooling Bloat

To ensure `tools-rs/` stays a lean force multiplier rather than a second project:
- Strict cap: core `xr-dev` stays under **~2,000–3,000 LOC** of clean Rust across small crates (`cli`, `ratchet`, `graph`, `pak`, `air15`).
- Zero heavy dependencies (standard `clap`, `serde`, `rayon`, `ignore`, `regex` — fast cold compile).
- Every `xr-dev` subcommand has unit tests (`cargo test`) run in `ubuntu-latest` CI.
- No custom MCP server until/unless `exec_run` + `xr-dev --json` proves insufficient in real daily use.
