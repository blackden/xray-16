#!/usr/bin/env bash
# Save-corpus verifier for OpenXRay CoP (.scop ALife saves).
#
# Validates .scop binary headers against src/xrGame/alife_storage_manager.cpp:
#   offset 0..4  : magic == 0xFFFFFFFF (u32 LE)
#   offset 4..8  : alife_version == 7  (ALIFE_VERSION = 0x0007, u32 LE)
#   offset 8..12 : uncompressed_size > 0 (u32 LE)
#   offset 12..N : compressed_payload > 0 (file_size - 12 > 0)
#
# Optional --engine <xr_3da> runs a bounded live load probe when CoP game data
# ($XR_COP_GAME_DIR or $HOME/Games/STALKER-CoP) is available.
#
# If the external .scop corpus directory is absent on forge/CI, exits 0 with a
# clear skip message unless --strict is set.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/../.." && pwd)"

CORPUS_DIR="${XR_SAVE_CORPUS_DIR:-${HOME}/Games/STALKER-CoP-save-corpus}"
MANIFEST_PATH="${SCRIPT_DIR}/save_corpus.manifest.json"
ENGINE_BIN=""
STRICT=0

usage() {
    cat <<'EOF'
Usage: verify_save_corpus.sh [OPTIONS]

Options:
  --corpus-dir <DIR>   Directory containing .scop saves [default: $XR_SAVE_CORPUS_DIR or ~/Games/STALKER-CoP-save-corpus]
  --manifest <FILE>    Save corpus manifest JSON [default: scripts/qa/save_corpus.manifest.json]
  --engine <xr_3da>    Optional xr_3da executable for live load verification when CoP data is present
  --strict             Fail (exit 1) if corpus directory or manifest saves are missing
  -h, --help           Show this help message
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --corpus-dir)
            [[ $# -ge 2 ]] || { echo "save-corpus: missing value for --corpus-dir" >&2; exit 2; }
            CORPUS_DIR="$2"
            shift 2
            ;;
        --manifest)
            [[ $# -ge 2 ]] || { echo "save-corpus: missing value for --manifest" >&2; exit 2; }
            MANIFEST_PATH="$2"
            shift 2
            ;;
        --engine)
            [[ $# -ge 2 ]] || { echo "save-corpus: missing value for --engine" >&2; exit 2; }
            ENGINE_BIN="$2"
            shift 2
            ;;
        --strict)
            STRICT=1
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            echo "save-corpus: unknown option '$1'" >&2
            usage >&2
            exit 2
            ;;
    esac
done

command -v python3 >/dev/null 2>&1 || {
    echo "save-corpus: python3 is required" >&2
    exit 1
}

if [[ ! -f "$MANIFEST_PATH" ]]; then
    echo "save-corpus: manifest not found at '$MANIFEST_PATH'" >&2
    exit 1
fi

# Always validate manifest schema even when external corpus dir is absent.
MANIFEST_ALIFE_VERSION="$(python3 - "$MANIFEST_PATH" <<'PY'
import json, sys
p = sys.argv[1]
with open(p, "r", encoding="utf-8") as f:
    doc = json.load(f)
if doc.get("version") != 1:
    sys.stderr.write(f"save-corpus: invalid manifest version {doc.get('version')!r}\n")
    sys.exit(1)
alife = doc.get("alife_version")
if not isinstance(alife, int) or alife != 7:
    sys.stderr.write(f"save-corpus: invalid manifest alife_version {alife!r} (expected 7)\n")
    sys.exit(1)
saves = doc.get("saves")
if not isinstance(saves, list):
    sys.stderr.write("save-corpus: manifest 'saves' must be an array\n")
    sys.exit(1)
for idx, item in enumerate(saves):
    if not isinstance(item, dict) or not item.get("name") or not item.get("rel_path") or not item.get("profile"):
        sys.stderr.write(f"save-corpus: invalid manifest saves[{idx}] entry\n")
        sys.exit(1)
print(alife)
PY
)"

if [[ ! -d "$CORPUS_DIR" ]]; then
    if [[ "$STRICT" -eq 1 ]]; then
        echo "save-corpus: FAIL — corpus directory not found at '$CORPUS_DIR' (--strict)" >&2
        exit 1
    fi
    echo "save-corpus: SKIP — external .scop corpus directory absent at '$CORPUS_DIR' (manifest valid, alife_version=${MANIFEST_ALIFE_VERSION}; pass --strict to require)"
    exit 0
fi

# Validate .scop headers in CORPUS_DIR (and verify manifest saves if --strict).
mapfile -t SCOP_FILES < <(find "$CORPUS_DIR" -type f -name '*.scop' | sort)

if [[ ${#SCOP_FILES[@]} -eq 0 ]]; then
    if [[ "$STRICT" -eq 1 ]]; then
        echo "save-corpus: FAIL — no .scop files found under '$CORPUS_DIR' (--strict)" >&2
        exit 1
    fi
    echo "save-corpus: SKIP — no .scop files found under '$CORPUS_DIR' (pass --strict to require)"
    exit 0
fi

python3 - "$MANIFEST_PATH" "$CORPUS_DIR" "$STRICT" "${SCOP_FILES[@]}" <<'PY'
import json, os, struct, sys

manifest_path = sys.argv[1]
corpus_dir = sys.argv[2]
strict = sys.argv[3] == "1"
scop_files = sys.argv[4:]

with open(manifest_path, "r", encoding="utf-8") as f:
    manifest = json.load(f)

expected_alife = manifest["alife_version"]
errors = []

if strict:
    for entry in manifest["saves"]:
        full = os.path.join(corpus_dir, entry["rel_path"])
        if not os.path.isfile(full):
            errors.append(f"missing manifest save '{entry['name']}' at {full}")

validated = 0
for path in scop_files:
    size = os.path.getsize(path)
    if size <= 12:
        errors.append(f"{path}: file too small ({size} bytes; need > 12 bytes for header + payload)")
        continue
    with open(path, "rb") as f:
        hdr = f.read(12)
    magic, alife_ver, uncomp_size = struct.unpack("<III", hdr)
    payload_size = size - 12
    if magic != 0xFFFFFFFF:
        errors.append(f"{path}: invalid magic 0x{magic:08X} (expected 0xFFFFFFFF)")
        continue
    if alife_ver != expected_alife:
        errors.append(f"{path}: invalid alife_version {alife_ver} (expected {expected_alife})")
        continue
    if uncomp_size == 0:
        errors.append(f"{path}: invalid uncompressed_size 0 (expected > 0)")
        continue
    if payload_size <= 0:
        errors.append(f"{path}: invalid compressed_payload {payload_size} (expected > 0)")
        continue
    validated += 1

if errors:
    for e in errors:
        sys.stderr.write(f"save-corpus: FAIL — {e}\n")
    sys.exit(1)

print(f"save-corpus: OK — validated {validated} .scop save header(s) (alife_version={expected_alife})")
PY

if [[ -n "$ENGINE_BIN" ]]; then
    if [[ ! -x "$ENGINE_BIN" ]]; then
        echo "save-corpus: FAIL — --engine '$ENGINE_BIN' is not executable" >&2
        exit 1
    fi
    GAME_DIR="${XR_COP_GAME_DIR:-${HOME}/Games/STALKER-CoP}"
    if [[ ! -d "$GAME_DIR" ]]; then
        if [[ "$STRICT" -eq 1 ]]; then
            echo "save-corpus: FAIL — CoP game data directory absent at '$GAME_DIR' for --engine load (--strict)" >&2
            exit 1
        fi
        echo "save-corpus: SKIP engine live load — CoP game data directory absent at '$GAME_DIR'"
        exit 0
    fi
    STAGE_DIR="$(mktemp -d)"
    trap 'rm -rf "$STAGE_DIR"' EXIT
    mkdir -p "$STAGE_DIR/_appdata_/savedgames" "$STAGE_DIR/_appdata_/logs"
    sed "s|\$fs_root\$|${GAME_DIR}|g" "${REPO_ROOT}/res/fsgame.ltx" > "$STAGE_DIR/fsgame.ltx" || {
        cp "${REPO_ROOT}/res/fsgame.ltx" "$STAGE_DIR/fsgame.ltx"
    }
    for scop in "${SCOP_FILES[@]}"; do
        base="$(basename "$scop" .scop)"
        cp "$scop" "$STAGE_DIR/_appdata_/savedgames/${base}.scop"
        if ! timeout 60 "$ENGINE_BIN" -fsltx "$STAGE_DIR/fsgame.ltx" -nosound -noprefetch -load "$base" >"$STAGE_DIR/out.log" 2>&1; then
            echo "save-corpus: FAIL — engine failed loading '${base}.scop'" >&2
            tail -n 30 "$STAGE_DIR/out.log" >&2 || true
            exit 1
        fi
    done
    echo "save-corpus: OK — engine loaded ${#SCOP_FILES[@]} .scop save(s)"
fi
