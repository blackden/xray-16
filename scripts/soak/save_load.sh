#!/usr/bin/env bash
# Save/load soak harness for OpenXRay on macOS.
#
# Drives N quicksave/quickload cycles via AppleScript key sends to the
# game window, then summarises whether anything went bad in the engine
# log (R_ASSERT, ALife format mismatch, 0x502 burst, crash). Cycles =
# F5 (quicksave) -> wait -> F9 (quickload) -> wait -> repeat.
#
# Tunable via env:
#   SOAK_CYCLES        — how many save+load round-trips (default 30)
#   SOAK_SAVE_DELAY    — seconds to wait after F5 before F9 (default 4)
#   SOAK_LOAD_DELAY    — seconds to wait after F9 before next F5 (default 12)
#   SOAK_LOG           — engine log path (default: auto-detect newest
#                        ~/Library/Application Support/OpenXRay/logs/openxray*.log,
#                        falling back to a recent ~/Library/Logs/OpenXRay/openxray.log)
#   SOAK_APP_NAME      — application name for AppleScript focus (default OpenXRay)
#   SOAK_RESULTS_DIR   — output dir (default: <repo>/build/soak-<timestamp>)
#
# Usage:
#   1. Launch OpenXRay.app, start a known game state, leave at idle.
#   2. Run this script from another Terminal (or `make soak`).
#
# DO NOT TOUCH KEYBOARD/MOUSE while soak runs — AppleScript needs the
# game to stay in focus to receive the key events.

set -euo pipefail

CYCLES="${SOAK_CYCLES:-30}"
SAVE_DELAY="${SOAK_SAVE_DELAY:-4}"
LOAD_DELAY="${SOAK_LOAD_DELAY:-12}"
APP_NAME="${SOAK_APP_NAME:-OpenXRay}"

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/../.." && pwd)"

discover_log() {
    local app_logs_dir="${HOME}/Library/Application Support/OpenXRay/logs"
    local fallback="${HOME}/Library/Logs/OpenXRay/openxray.log"
    local newest=""
    if [[ -d "$app_logs_dir" ]]; then
        newest="$(ls -t "$app_logs_dir"/openxray*.log 2>/dev/null | head -1 || true)"
    fi
    if [[ -n "$newest" && -f "$newest" ]]; then
        printf '%s\n' "$newest"
        return 0
    fi
    if [[ -f "$fallback" ]] && [[ -n "$(find "$fallback" -mmin -60 2>/dev/null || true)" ]]; then
        echo "soak: WARNING: no engine log in '$app_logs_dir'; falling back to recent $fallback" >&2
        printf '%s\n' "$fallback"
        return 0
    fi
    echo "soak: no engine log found under '$app_logs_dir/openxray*.log' (and no recent '$fallback')." >&2
    echo "      Launch the game first or set SOAK_LOG=/path/to/openxray.log." >&2
    return 1
}

if [[ -n "${SOAK_LOG:-}" ]]; then
    LOG="${SOAK_LOG}"
else
    LOG="$(discover_log)"
fi

if [[ ! -f "$LOG" ]]; then
    echo "soak: engine log not found at $LOG" >&2
    exit 1
fi

START_LINES=$(wc -l < "$LOG" | tr -d ' ')
START_TS=$(date +%s)
RESULTS_DIR="${SOAK_RESULTS_DIR:-${REPO_ROOT}/build/soak-$(date +%Y%m%d-%H%M%S)}"
mkdir -p "$RESULTS_DIR"
RESULTS_LOG="$RESULTS_DIR/run.log"

echo "soak: cycles=$CYCLES save_delay=${SAVE_DELAY}s load_delay=${LOAD_DELAY}s"
echo "soak: log=$LOG"
echo "soak: results dir=$RESULTS_DIR"
echo "soak: engine log starts at line $START_LINES"
echo "soak: focusing $APP_NAME in 3 seconds — DO NOT TOUCH INPUT"
sleep 3

# Focus the running game window without accidentally launching an installed .app
# when an unbundled xr_3da is running.
if pgrep -f "${APP_NAME}\.app/Contents/MacOS/" >/dev/null 2>&1; then
    osascript -e "tell application \"${APP_NAME}\" to activate" 2>/dev/null \
        || osascript -e 'tell application "System Events" to set frontmost of process "xr_3da" to true' \
        || { echo "soak: could not focus ${APP_NAME}.app" >&2; exit 1; }
elif pgrep -x xr_3da >/dev/null 2>&1; then
    osascript -e 'tell application "System Events" to set frontmost of process "xr_3da" to true' \
        || { echo "soak: could not focus xr_3da process" >&2; exit 1; }
else
    echo "soak: neither ${APP_NAME}.app nor xr_3da is running" >&2
    exit 1
fi
sleep 1

press_key() {
    # macOS virtual keycodes: F5=96, F6=97, F9=101.
    local keycode="$1"
    osascript -e "tell application \"System Events\" to key code $keycode"
}

# Keybinds in user.ltx: bind quick_save kF5, bind quick_load kF9.
SAVE_KEY="${SOAK_SAVE_KEY:-96}"   # F5 by default — match user.ltx
LOAD_KEY="${SOAK_LOAD_KEY:-101}"  # F9 by default — match user.ltx

for ((i = 1; i <= CYCLES; i++)); do
    cycle_start=$(date +%s)

    echo "soak: cycle $i/$CYCLES — save (key $SAVE_KEY)" | tee -a "$RESULTS_LOG"
    press_key "$SAVE_KEY"
    sleep "$SAVE_DELAY"

    echo "soak: cycle $i/$CYCLES — load (key $LOAD_KEY)" | tee -a "$RESULTS_LOG"
    press_key "$LOAD_KEY"
    sleep "$LOAD_DELAY"

    cycle_end=$(date +%s)
    echo "soak: cycle $i took $((cycle_end - cycle_start))s" >> "$RESULTS_LOG"
done

END_TS=$(date +%s)
END_LINES=$(wc -l < "$LOG" | tr -d ' ')

# Extract the log slice for this run.
tail -n "+$((START_LINES + 1))" "$LOG" > "$RESULTS_DIR/engine-slice.log"

# Summary counts.
{
    echo "==== soak summary ===="
    echo "cycles_run:        $CYCLES"
    echo "wall_seconds:      $((END_TS - START_TS))"
    echo "log_lines_added:   $((END_LINES - START_LINES))"
    echo
    echo "==== error counts (in slice) ===="
    for pat in 'R_ASSERT' '! ALife save format' 'shader compilation failed' \
               '0x502' 'OpenGL: 0x' 'FATAL' 'crash' 'segmentation fault'; do
        case "$pat" in
            crash|'segmentation fault')
                c=$(grep -ic "$pat" "$RESULTS_DIR/engine-slice.log" || true)
                ;;
            *)
                c=$(grep -c "$pat" "$RESULTS_DIR/engine-slice.log" || true)
                ;;
        esac
        printf '  %-32s %s\n' "$pat" "${c:-0}"
    done
} | tee "$RESULTS_DIR/summary.txt"

echo
echo "soak: full slice at $RESULTS_DIR/engine-slice.log"
echo "soak: summary at    $RESULTS_DIR/summary.txt"
