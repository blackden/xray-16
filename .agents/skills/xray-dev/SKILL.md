---
name: xray-dev
description: Canonical 4-step `xr-dev` loop for scoped modular OpenXRay development, verification, and anti-drift enforcement.
---

# `xr-dev` Development Loop

Use `xr-dev` for all OpenXRay C++/CMake/ratchet work. Do not run raw `cmake`, `ctest`, `clang-format`, or ad-hoc dependency greps.

## 4-Step Loop (Every Task)

1. **Inspect boundary before editing:**
   ```bash
   xr-dev graph <module>
   ```
   Read the exact `cmake_links`, `has_root_src_include`, `forbidden_includes`, and `singleton_refs`. Never wander outside the Issue's allowed path prefixes.

2. **Edit only inside the assigned module corridor:**
   - Respect the 5-layer DAG (`L4 -> L3 -> L2 -> L1 -> L0`; no peer L2 includes; no upward includes).
   - Update `docs/modules/<module>.md` (`<= 150` lines) in the same PR if the public contract changes.
   - Add or update unit tests (`tests/<module>/`) for any L0–L3 behavior change.

3. **Build, test, and run the quality gate:**
   ```bash
   xr-dev build linux-headless-debug --jobs 2 --errors-only && xr-dev test && xr-dev check
   xr-dev pak verify res/gamedata --allowlist scripts/qa/pak_legacy_allowlist.json
   ```
   - While `hal9000` is online, keep `forge` to `xr-dev check`, `xr-dev pak verify`, and targeted single-module builds (`--target <mod> --jobs 2`) while full `linux-headless-debug` / `linux-asan-ubsan` (`hal test --asan --all` with `llvm-symbolizer` fail-closed) builds and `CTest` run on `hal9000` via `xr-dev hal` (Lead/Owner).
   - If building locally on `forge` when `hal9000` is unavailable, cap `--jobs 2` under concurrent worktrees.
   - Scope formatting fixes with `xr-dev check --fix-format --paths <dir>` (or `--staged`; `25`-file ceiling; bulk formatting requires `--allow-bulk-format` in an isolated `style:` PR).
   - Keep `scripts/qa/pak_legacy_allowlist.json` at `<= 4` entries. Fix any `.clang-format`, doc-budget, test-link-hygiene, or ratchet regression reported by `xr-dev check` before finishing.

4. **Verify zero scope drift:**
   ```bash
   xr-dev graph --scope-check origin/main
   ```
   Confirm every modified file belongs to the Issue's allowed module corridor.

## Restrictions
- Never run `xr-dev air15`, `xr-dev mac`, `xr-dev hal`, `git push` (any form, including `--force` and `--force-with-lease`), `sudo`, or `rm -rf` from `claude-worker`.
- Never run `git commit --amend` on published commits (non-rewritable branch history; fix forward or `git revert`).
- Never create `notes/` or `.claude/agents/`.
