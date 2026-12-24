# Soak harnesses

Long-running stability tests that drive the engine through repetitive
operations and inspect the engine log for regressions (Level C milestone
acceptance per `WORKFLOW.md` §5).

## save_load.sh

30-cycle quicksave/quickload soak. Drives the game via AppleScript key
sends (`F5` = save, `F9` = load per default `user.ltx` keybinds), waits
between cycles, then summarises the emitted engine log slice.

**Run:**

1. Launch `OpenXRay.app`, start a game, get to a known idle state
   (e.g., Yanov station outside, no NPCs nearby).
2. From a Terminal:

   ```bash
   make soak
   # or directly:
   ./scripts/soak/save_load.sh
   ```

   Or with overrides:

   ```bash
   SOAK_CYCLES=50 SOAK_LOAD_DELAY=15 ./scripts/soak/save_load.sh
   ```

3. Do not touch keyboard/mouse during the run. AppleScript needs the
   game window in focus to receive key events.

**Output:**

- Per-run results dir under `build/soak-<timestamp>/` (gitignored):
  - `run.log` — per-cycle timing.
  - `engine-slice.log` — engine log lines emitted during the run.
  - `summary.txt` — error counts for `R_ASSERT`, `! ALife save format`,
    `0x502`, shader compilation failures, and crashes.

**Pass criteria:**

- All configured cycles (default `30`) complete without crash.
- `R_ASSERT` count = `0`.
- `! ALife save format` count = `0`.
- No `FATAL` / `crash` / `segmentation fault` lines.
- No unexpected `0x502` / OpenGL error bursts.

**Environment:**

| Var | Default | Notes |
|---|---|---|
| `SOAK_CYCLES` | `30` | Number of save+load round-trips. |
| `SOAK_SAVE_DELAY` | `4` | Seconds to wait after save before triggering load. |
| `SOAK_LOAD_DELAY` | `12` | Seconds to wait after load before next save (level reload time). |
| `SOAK_SAVE_KEY` | `96` | macOS virtual keycode (`F5`). Override if `bind quick_save` is non-default. |
| `SOAK_LOAD_KEY` | `101` | macOS virtual keycode (`F9`). Override if `bind quick_load` is non-default. |
| `SOAK_LOG` | Auto-detected | Newest `~/Library/Application Support/OpenXRay/logs/openxray*.log`, falling back to `~/Library/Logs/OpenXRay/openxray.log`. |
| `SOAK_APP_NAME` | `OpenXRay` | Application name for AppleScript focus. |
| `SOAK_RESULTS_DIR` | `build/soak-<timestamp>` | Output directory for `run.log`, `engine-slice.log`, `summary.txt`. |

**Limitations:**

- AppleScript key sends require the game window in focus the entire run;
  do not switch apps. A 30-cycle soak takes ~8–9 minutes.
- macOS may prompt for Accessibility permission the first time
  AppleScript sends key events; approve Terminal in System Settings ->
  Privacy & Security -> Accessibility.
- The script scrapes the engine log and does not parse save files
  directly; deserialization drift that produces no log line won't be caught.
