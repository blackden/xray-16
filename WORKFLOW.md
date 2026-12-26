# Modular X-Ray Engine — Engineering Workflow & Operating Standard

**Companion Documents:** `PLAN.md` (Architecture Blueprint), `ROADMAP.md` (Milestones M0–M5+), `TOOLING.md` (Agent Rails & `xr-dev`), `docs/standards/STUDIO_ENGINEERING_STANDARD.md` (10-Pillar Studio Standard)
**Primary Repository:** `github.com/blackden/xray-16` (`main` branch, protected)
**Task Tracker:** GitHub Projects (Kanban) + GitHub Issues + Milestones (`M0`..`M5`)

---

## 1. Team Topology & Responsibilities (RACI)

This project operates as a structured 3-tier engineering team across two workstations (`forge` Linux + `air15` macOS M4) and GitHub Actions CI:

| Role | Actor | Owns | Cannot Do |
|---|---|---|---|
| **Product Owner & Architect** | Project Owner (`ragnar`) | Priority & scope (`Ready` queue), architectural decisions (`ADR`), live gameplay/visual acceptance (`Air15`), milestone sign-off, privileged ops (`sudo`, force-push, prod/host changes) | — |
| **Tech Lead & Acceptor** | Orchestrator (`Antigravity` / Lead Agent) | Translating `ROADMAP.md` into `Task Briefs`, branch/PR orchestration, `forge` telemetry & inspections, running verification gates, independent diff acceptance, autonomous squash-merge of **low-risk technical PRs** (after green CI + `reviewer` + `arch-ratchet`), normal non-force `git push` | Cannot merge architectural (`ADR`), `Air15`, or milestone-closing PRs without Owner sign-off; never runs `sudo`, `rm -rf`, force-push, or reads secrets |
| **Implementation & Review Units** | `claude-worker` (`scout`, `executor`, `reviewer`) | Narrow scoped C++/Rust/CMake implementation (`executor`), deep read-only archaeology (`scout`), independent fresh-context diff audit (`reviewer`) | Never runs `git push`, `sudo`, `rm -rf`, server SSH, or self-accepts its own changes |

---

## 2. Task Tracker (Single Source of Truth)

All live work lives exclusively in **GitHub Projects + GitHub Issues + Milestones (`M0`–`M5`)**. Do **not** maintain duplicate local checklist files like `STATUS.md`.

### 2.1 Kanban Columns (`GitHub Projects`)
1. **`Backlog`** — Planned issues mapped to Milestones `M0`–`M5`.
2. **`Ready`** — Groomed issues approved for execution (must contain a complete `Task Brief`, module scope, verification level `A/B/C`, and DoD).
3. **`In Progress`** — Active branch exists (`mX/NN-slug`) and implementation is underway.
4. **`Review`** — PR opened (`Closes #NN`), automated CI + `arch-ratchet` + `claude-worker reviewer` + Lead inspection running.
5. **`Air15`** — Waiting for live verification on Apple M4 (`air15`) per Verification Matrix (Level B/C).
6. **`Done`** — PR squash-merged into `main` (auto-moved by GitHub Projects workflow).

### 2.2 Required Issue Labels
- **Layer:** `layer:L0`, `layer:L1`, `layer:L2`, `layer:L3`, `layer:L4`, `area:tools`, `area:ci`, `area:docs`
- **Risk / Gate:** `gate:auto-merge`, `gate:air15`, `gate:adr`, `gate:milestone`
- **Type:** `refactor`, `prune`, `bug`, `feature`, `test`, `perf`

### 2.3 Tooling Prerequisite (`M0.1`–`M0.3`)
Install and authenticate GitHub CLI (`gh`) on `forge` with both `repo` and `project` scopes (`gh auth refresh -s project` if `project` is missing), enable Issues on the fork (`gh repo edit blackden/xray-16 --enable-issues`), and set the default repo immediately after cloning (`gh repo set-default blackden/xray-16`) so the Tech Lead can create Issues/PRs and move Kanban cards cleanly without ever targeting upstream `OpenXRay/xray-16`.

---

## 3. Git Branching, Pull Requests & Commit Standard

### 3.1 Trunk-Based Development
- **`main` is always green.** Never leave `main` failing CI or broken on golden saves.
- Every Issue `#NN` gets one short-lived branch:
  - Format: `m<milestone>/<issue-num>-<short-slug>` (e.g., `m1/14-prune-gamespy`, `m2/31-sdl3-window-events`)
  - Target lifetime: **hours to 1–2 sessions** (split anything bigger into vertical slices).
- Every branch merges via **1 Pull Request → Squash-merge** with `Closes #NN`. Because `blackden/xray-16` is a fork of `OpenXRay/xray-16`, always create PRs explicitly with `gh pr create -R blackden/xray-16 -B main` (never let `gh` default to upstream).
- Commit title format (**Conventional Commits**):
  - `<type>(<module>): <imperative summary> (#NN)`
  - Types: `feat`, `fix`, `refactor`, `prune`, `perf`, `test`, `build`, `ci`, `docs`, `chore`
  - Example: `refactor(audio): isolate IAudio and port EFX/HRTF (#38)`
- Bulk formatting commits (`.clang-format`) are isolated in dedicated `style:` PRs and registered in `.git-blame-ignore-revs`. Normal edits MUST scope `xr-dev check --fix-format` with `--paths <prefix>` or `--staged` (`25`-file ceiling; bulk formatting requires `--allow-bulk-format`).
- **Non-rewritable branch history:** `git commit --amend` on published commits, `git push --force`, and `git push --force-with-lease` are `FORBIDDEN` on shared or published branches. Correct mistakes forward with a new commit or revert merged commits via `git revert <squash-sha>`.

---

## 4. End-to-End Ticket Lifecycle (6 Steps)

```
Ready (Task Brief + xr-dev graph baseline + DoD)
  → In Progress (branch mX/NN-slug + claude-worker executor)
  → Forge Gate (xr-dev build + xr-dev test + xr-dev check + xr-dev graph --scope-check)
  → Review (fresh-context claude-worker reviewer + Lead inspection + PR + Dual CI)
  → Air15 Gate (if Level B/C: xr-dev air15 live check on M4 Air + Owner sign-off)
  → Done (Squash-merge to main + auto-close Issue)
```

### 4.1 Merge Authority Matrix (Risk-Based Semi-Autonomy)

| PR Category | Label | Required Gates Before Merge | Who Merges |
|---|---|---|---|
| **Low-risk technical** (L0 modules, unit tests, `tools-rs`, docs/passports, CMake/preset hygiene, compiler warnings) | `gate:auto-merge` | `forge` `xr-dev check` (incl. `pak_legacy_allowlist.json <= 4` and test link hygiene) + `clang-format` + fresh `reviewer` + green dual CI (`ubuntu` + `macos`); **for any PR touching C++, `Externals/`, or `tests/`:** mandatory `xr-dev hal test --asan --all` (`llvm-symbolizer` fail-closed) | **Tech Lead (autonomous)** |
| **Platform / Visual / Audio / Gameplay** (L1 `platform`, L2 `render`/`audio`/`ui_core`, L3 shutdown, L4 `game/cop`) | `gate:air15` | All Level A gates (incl. `xr-dev hal test --asan --all` with `llvm-symbolizer` fail-closed) **plus** Level B live check on `air15`/`air13` with default `MTL_DEBUG_LAYER=1` + `METAL_DEVICE_WRAPPER_TYPE=1` (1–2 targeted golden saves) | **Owner sign-off** (then Tech Lead or Owner merges) |
| **Architectural change** (new/modified layer boundary, new dependency, new `ADR`) | `gate:adr` | Accepted `docs/adr/NNNN-*.md` + Level A/B gates | **Owner sign-off** |
| **Milestone closeout (`M0`–`M4`)** | `gate:milestone` | Full Level C verification + ratchet tightening + `CHANGELOG.md` + release tag | **Owner sign-off** |

### 4.2 Subagent (`claude-worker`) Operating Rules
1. **Hybrid delegation rule:** `claude-worker` (`executor` + 1 fresh-context `reviewer`) is **required** for all C++, CMake logic, and Rust (`tools-rs/`) implementation. Pure documentation, formatting config, GitHub templates, and CI workflow scaffolding may be authored directly by the Tech Lead or a docs worker without spawning `claude-worker`.
2. One `executor` run = **one atomic vertical slice** (1 module or 1 pruning target; never "refactor the whole engine").
3. Every `executor` brief must explicitly list: target files, out-of-scope files, exact verification commands, and whether a `docs/modules/<module>.md` passport update is required.
4. The `executor`'s claim of "tests pass" is **never** acceptance. The Tech Lead must inspect `git diff` and verify local build/`CTest`/`arch-ratchet`. Every non-trivial C++/CMake/Rust PR requires 1 fresh-context `reviewer` pass; after trivial fixes (e.g., formatting, typos, minor review nits), no second `reviewer` pass is needed once the Tech Lead has inspected `git diff` and verified local checks pass.
5. For parallelizable slices across independent modules (e.g., `M2.1` `math` + `cdb` + `materials`), use isolated worktrees/branches and merge sequentially so `arch-ratchet` ceilings stay monotonic. Because `forge` has **4 vCPU / 7.6 GiB RAM**, cap parallel C++ builds with `--jobs 2` (or serialize heavy linking/`ASan` runs) and share one `CCACHE_DIR` across worktrees to avoid OOM.

---

## 5. Three-Level Verification Matrix

| Level | When It Runs | Where | Checks | Target Time |
|---|---|---|---|---|
| **Level A — Fast Automated** | Every PR (plus `hal` sanitizer gate for C++/`Externals/`/`tests/` PRs) | `forge` + `hal9000` + GitHub Actions (`ubuntu-latest`, `macos-latest`) | `xr-dev check` (4-metric ratchet, doc links, no `notes/`, `pak_legacy_allowlist.json <= 4`, test external-link hygiene), `.clang-format` on changed files, `xr-dev pak verify res/gamedata --allowlist scripts/qa/pak_legacy_allowlist.json`, `macos-arm64` build, and **mandatory `xr-dev hal test --asan --all` (`llvm-symbolizer` fail-closed; exits `EXIT_PREREQ` if missing)** for C++/`Externals/`/`tests/` PRs | 2–6 min |
| **Level B — Targeted Live** | Any PR touching `L1: platform`, `L2: render`/`audio`/`ui_core`, `L3: engine` shutdown, or `L4: game/cop` | `air15` / `air13` (single ~3–4 GB incremental build dir) | Launch CoP against `~/Games/STALKER-CoP` via `xr-dev mac verify` with **default `MTL_DEBUG_LAYER=1` + `METAL_DEVICE_WRAPPER_TYPE=1`** (`--no-metal-validation` opt-out only for explicit benchmarks) and verify **1–2 targeted golden saves** matching the changed subsystem | 3–5 min |
| **Level C — Full Milestone Acceptance** | End of each Milestone (`M0`–`M5+`) | `hal9000` + `air15` / `air13` + GitHub Actions | All **5 golden CoP saves** (`MTL_DEBUG_LAYER=1` + `METAL_DEVICE_WRAPPER_TYPE=1`), MacBook lid wake-from-sleep test, `xr-dev hal test --asan --all` (`llvm-symbolizer` fail-closed), `linux-ubsan-opt` + `linux-tsan` + `xr-dev hal diff`, **golden `.xr` SHA-256 round-trip gate (`xr-dev hal xr-golden`, manifest `scripts/qa/xr_golden_sha256.json`)**, `Tracy` 60 FPS thermal check on M4 Air, 30-cycle `scripts/soak/save_load.sh`, clean exit 10/10, fresh CI `.app`/`.dmg` install | 20–40 min |

---

## 6. Documentation Budget & Session Memory

To permanently prevent repository bloat (such as the legacy 184k-line `notes/` dump), the repository enforces a strict documentation budget checked by `arch-ratchet`:

### 6.1 Allowed Living Documents
1. **5 Root Anchor Files (updated in place, never duplicated):**
   - `README.md` — Project overview, quick build & run instructions (≤1 page).
   - `PLAN.md` — Approved architectural blueprint.
   - `ROADMAP.md` — Milestones `M0`–`M5+`, module mapping, risks, proactive proposals.
   - `WORKFLOW.md` — This operating standard.
   - `TOOLING.md` — Narrow deterministic agent tooling (`xr-dev`) & anti-drift guardrails.
2. **`AGENTS.md` (strictly ≤ 150 lines):** Concise machine-facing rules for `claude-worker` (presets, L0–L4 layer laws, verification commands, forbidden patterns).
3. **`docs/adr/NNNN-slug.md` (≤ 1 page each):** Architecture Decision Records (`Proposed` / `Accepted` / `Superseded`). Any boundary or dependency change requires an ADR.
4. **`docs/modules/<module>.md` (≤ 150 lines each):** Authoritative module passport for every L0–L4 module (created/updated in the **same PR** that isolates or changes the module's public contract — enforced at `Review`).
5. **`docs/standards/*.md`:** Cross-project studio engineering standards and adoption briefs (e.g., `STUDIO_ENGINEERING_STANDARD.md`, `LIBREMAGICKA_ADOPTION_BRIEF.md`).
6. **`CHANGELOG.md`:** User-facing milestone release notes updated during Milestone Ceremony.

### 6.2 Strictly Forbidden in Git (Blocked by `arch-ratchet`)
- No `notes/` directory, no `.claude/agents/` role dumps, no raw compiler/IWYU/complexity dumps, no temporary session diaries.
- Investigation logs, crash traces, screenshots, and benchmark dumps belong in **GitHub Issue / PR comments** or local non-tracked scratch space.

### 6.3 30-Second Session Bootstrap Protocol
Every new working session (interactive or `/goal`) starts with the same 4-step read-only check:
1. Check `git status` and current `main` HEAD.
2. Query GitHub Projects (`gh`) for active `In Progress`, `Air15`, and top `Ready` cards in the current Milestone.
3. Read only the relevant `docs/modules/<module>.md` passport(s) and recent `ADR`s touched by the target card.
4. Confirm quota headroom (`Quota Guard`) before spawning `claude-worker` jobs.

---

## 7. Incident Response, Milestone Ceremony & Host Hygiene

### 7.1 Stop-the-Line Policy (15-Minute Rule)
If a merged commit breaks `main` CI or causes a live regression on `air15`:
1. **Fix forward only if** the root cause and fix are obvious and verifiable within **15 minutes**.
2. **Otherwise immediately run `git revert <squash-sha>`** on `main` (single-command revert thanks to Squash-merge), restore green CI, open a `bug` Issue referencing the reverted PR, and fix cleanly on a new branch.
3. Never stack new feature PRs on top of a red `main`.

### 7.2 Milestone Closeout Ceremony (`M0` → `M4`)
A Milestone is closed **only** when all 6 steps complete:
1. All Milestone Issues are in `Done` (any deferred scope is explicitly moved to the next Milestone with a comment).
2. **Level C** full verification passes on `forge`, `air15`, and GitHub Actions.
3. **Ratchet lock:** lower the ceilings in `tools/ratchet_baseline.json` to match the new reduced baseline (progress is locked permanently).
4. Update `CHANGELOG.md` and create an annotated git tag (`v0.1.0-m1`, `v0.2.0-m2`, `v0.3.0-m3`, `v1.0.0`).
5. **Air15 disk hygiene:** verify single incremental build dir stays within ~3–4 GB, check `df -h` free space on the 256 GB SSD, confirm log rotation is working.
6. **3-Bullet Retro:** post a concise comment on the closed Milestone (`What accelerated us / What slowed us / One WORKFLOW.md tweak`).

### 7.3 Session Modes & Quota Guard
- **Interactive sessions:** Best for `ADR` design, tricky `Air15` debugging, and Milestone closeouts (1–2 cards per session).
- **Batch `/goal` sessions:** Owner moves 2–5 independent `Ready` cards (typically `gate:auto-merge` or up to `Air15` queue); Tech Lead executes them sequentially/in parallel worktrees and leaves a concise summary with PR links.
- **Quota Guard:** At `<=20%` quota remaining, finish only the active atomic step and pause new subagents; at `<=10%`, save a clean checkpoint comment on the active GitHub Issue and stop cleanly.

### 7.4 1-to-1 Regression Rule (`fix` PRs)
Every `fix` PR `MUST` include at least one deterministic regression test (`CTest`, Rust unit test, or `xr-dev` validator/ratchet check) that fails on the unpatched defect and passes after the fix (`RED -> FIX -> GREEN`). Merging a bug fix without a mechanical regression guard requires an explicit waiver in the PR summary explaining why the failure mode cannot be tested deterministically.

### 7.5 24-Hour Flaky Test Quarantine (`RFC 2119`)
Tests `MUST` remain deterministic (`fixed_dt`, fixed PRNG seed, zero wall-clock time dependencies inside simulation). Any test that fails non-deterministically on an unchanged commit `MUST` be fixed or tagged `flaky` (with a linked `bug` Issue referencing the failure log) within **24 hours**. Leaving unquarantined flaky tests active in the `main` gate is `FORBIDDEN`.

### 7.6 Feature Flags (`cvar`) for Long-Lived Work
Multi-session features and major subsystem migrations (such as `SDL_GPU` rendering or experimental gameplay modes) `MUST NOT` linger in stale long-lived branches. They `MUST` land incrementally on `main` behind a default-off runtime console variable (`cvar`) / kill switch (e.g., `r_backend opengl|sdl_gpu`) so default user builds remain unaffected while CI and targeted runs exercise both paths continuously.

### 7.7 Blameless 5-Whys -> Mechanical Ban
After any escaped defect reaches `main` or a tagged release, the fix or follow-up Issue `MUST` record two outputs in the PR/Issue thread:
1. **Blameless 5-Whys Root Cause:** Identify which missing compiler flag, sanitizer, oracle, or validation gate allowed the bug class to pass (never blame an actor).
2. **Mechanical Ban:** Add a new automated check in `xr-dev`, `CMake`, CI, or `CTest` so that entire bug class is blocked mechanically going forward.

---

## 8. Standard Templates

> During `M0.6`, templates 8.1 and 8.2 are also installed into `.github/ISSUE_TEMPLATE/task_brief.md` and `.github/pull_request_template.md` so GitHub populates them automatically.

### 8.1 GitHub Issue (`Task Brief`)
```markdown
## Goal
<1–2 sentences describing the exact outcome.>

## Scope & Module Layer
- Milestone: M<X> (<task ID from ROADMAP.md>)
- Target module(s): <e.g., L2: audio (`src/audio/`)>
- Out of scope: <explicitly state what NOT to touch>

## Acceptance Criteria (DoD)
- [ ] <concrete behavioral/architectural check>
- [ ] `arch-ratchet` passes (no metric increase)
- [ ] `CTest` passes on `forge` (`linux-headless-debug`)
- [ ] Module passport `docs/modules/<module>.md` created/updated (if contract changed)

## Verification Level
- [ ] Level A (`forge` + dual CI) — eligible for `gate:auto-merge`
- [ ] Level B (`air15` targeted saves: <list 1–2 golden saves>)
- [ ] Level C (full Milestone closeout)
```

### 8.2 Pull Request Template
```markdown
Closes #<NN>

## Summary
- <bullet 1>
- <bullet 2>

## Architecture & Ratchet Delta
- `root_src_include_targets`: X → Y
- `forbidden_layer_includes`: X → Y
- `global_singleton_refs_l0_l3`: X → Y
- `legacy_platform_macros`: X → Y
- Module passport updated: `docs/modules/<module>.md` (or N/A)

## Verification
- [ ] `xr-dev build linux-headless-debug --errors-only && xr-dev test`
- [ ] `xr-dev check` + `xr-dev graph --scope-check origin/main`
- [ ] Fresh-context `claude-worker reviewer` clean
- [ ] Dual GitHub Actions CI green (`ubuntu-latest` + `macos-latest`)
- [ ] `xr-dev air15` live check (if Level B/C): <saves tested + result>
```

### 8.3 Module Passport Template (`docs/modules/<module>.md`, ≤150 lines)
```markdown
# Module: <name> (Layer L<0–4>)

## Purpose
<2–3 sentences: single clear responsibility.>

## Allowed Dependencies
- Lower layers: `<e.g., L0: core, math>`
- External libraries: `<e.g., OpenAL Soft>`
- Forbidden: <explicitly note peer/upward layers>

## Public Contract (`include/<module>/`)
- `<Header.hpp>`: `<IInterface>` — <short role>

## Invariants & Ownership
- <threading model, lifetime/shutdown order, memory ownership>

## Verification
- Unit tests: `ctest -R <module>`
- Live oracle (if applicable): <golden save(s)>
```

### 8.4 ADR Template (`docs/adr/NNNN-slug.md`, ≤1 page)
```markdown
# ADR-NNNN: <Short Decision Title>

- **Status:** Proposed | Accepted | Superseded by ADR-XXXX
- **Date:** YYYY-MM-DD

## Context
<What concrete problem or constraint triggered this decision?>

## Decision
<What we chose, stated unambiguously.>

## Consequences
- **Gains:** <what improves>
- **Trade-offs:** <what we give up or defer>
- **6-Month Maintenance Cost:** <realistic upkeep impact>
```
