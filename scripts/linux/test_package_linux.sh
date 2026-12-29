#!/usr/bin/env bash
# Deterministic 1-to-1 unit test for scripts/linux/package_linux.sh and the
# generated portable `openxray` launcher script.

set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
PKG_SCRIPT="${REPO_ROOT}/scripts/linux/package_linux.sh"

echo "==> Checking syntax of scripts/linux/package_linux.sh"
bash -n "${PKG_SCRIPT}"

TMP_DIR="$(mktemp -d)"
USER_TAG="$(id -un | tr ' ' '_')"
TMP_OVERLAY_BACKUP=""
USER_OVERLAY_LINK="/tmp/openxray-data-${USER_TAG}"
if [ -L "${USER_OVERLAY_LINK}" ]; then
    TMP_OVERLAY_BACKUP="$(readlink "${USER_OVERLAY_LINK}")"
fi

cleanup() {
    if [ -n "${TMP_OVERLAY_BACKUP}" ]; then
        ln -sfn "${TMP_OVERLAY_BACKUP}" "${USER_OVERLAY_LINK}"
    elif [ -L "${USER_OVERLAY_LINK}" ]; then
        target="$(readlink "${USER_OVERLAY_LINK}" || true)"
        case "${target}" in
            "${TMP_DIR}"*) rm -f "${USER_OVERLAY_LINK}" ;;
        esac
    fi
    rm -rf "${TMP_DIR}"
}
trap cleanup EXIT

MOCK_PKG="${TMP_DIR}/bundle/OpenXRay-test-Linux-x86_64"
mkdir -p "${MOCK_PKG}/openal/hrtf"
touch "${MOCK_PKG}/fsgame.ltx"
touch "${MOCK_PKG}/openal/hrtf/default-44100.mhr"

# Extract the exact `openxray` launcher embedded in package_linux.sh.
awk '
    /^cat > "\$\{PKG_DIR\}\/openxray" <<\x27EOF\x27$/ { cap = 1; next }
    cap && /^EOF$/ { cap = 0; exit }
    cap { print }
' "${PKG_SCRIPT}" > "${MOCK_PKG}/openxray"

if [ ! -s "${MOCK_PKG}/openxray" ]; then
    echo "ERROR: failed to extract openxray launcher from ${PKG_SCRIPT}" >&2
    exit 1
fi
chmod +x "${MOCK_PKG}/openxray"
bash -n "${MOCK_PKG}/openxray"

cat > "${MOCK_PKG}/xr_3da" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
{
    printf 'OPENXRAY_FSGAME_LTX=%s\n' "${OPENXRAY_FSGAME_LTX:-}"
    printf 'ALSOFT_LOCAL_PATH=%s\n' "${ALSOFT_LOCAL_PATH:-}"
    for arg in "$@"; do
        printf 'ARG=%s\n' "${arg}"
    done
} > "${MOCK_XR3DA_OUT}"
EOF
chmod +x "${MOCK_PKG}/xr_3da"

assert_eq() {
    local actual="$1"
    local expected="$2"
    local label="$3"
    if [ "${actual}" != "${expected}" ]; then
        echo "FAIL [${label}]: got '${actual}', expected '${expected}'" >&2
        exit 1
    fi
}

run_dry() {
    local home_dir="$1"
    shift
    env -i \
        PATH="${PATH}" \
        HOME="${home_dir}" \
        "$@" \
        "${MOCK_PKG}/openxray" --dry-run
}

# 1. Missing game data must fail (even though bundled reference fsgame.ltx exists in MOCK_PKG).
HOME_EMPTY="${TMP_DIR}/home_empty"
mkdir -p "${HOME_EMPTY}"
set +e
err_out="$(run_dry "${HOME_EMPTY}" 2>&1)"
rc=$?
set -e
if [ "${rc}" -eq 0 ]; then
    echo "FAIL [missing-data]: expected non-zero exit when only reference fsgame.ltx exists" >&2
    exit 1
fi
if ! printf '%s\n' "${err_out}" | grep -q "fsgame.ltx) not found"; then
    echo "FAIL [missing-data]: unexpected error message: ${err_out}" >&2
    exit 1
fi

# Explicit nonexistent OPENXRAY_FSGAME_LTX must also fail.
set +e
err_env="$(run_dry "${HOME_EMPTY}" OPENXRAY_FSGAME_LTX="${TMP_DIR}/does_not_exist.ltx" 2>&1)"
rc_env=$?
set -e
if [ "${rc_env}" -eq 0 ]; then
    echo "FAIL [bad-env-fsltx]: expected non-zero exit for nonexistent OPENXRAY_FSGAME_LTX" >&2
    exit 1
fi

# 2. Discovery cascade: Path 4 (Steam path with spaces) -> Path 3 (~/Games) -> Path 2 (adjacent) -> Path 1 (env)
HOME_CASCADE="${TMP_DIR}/My Home With Spaces"
STEAM_FSLTX="${HOME_CASCADE}/.local/share/Steam/steamapps/common/Stalker Call of Pripyat/fsgame.ltx"
GAMES_FSLTX="${HOME_CASCADE}/Games/STALKER-CoP/fsgame.ltx"
PARENT_STALKER_FSLTX="${TMP_DIR}/bundle/STALKER-CoP/fsgame.ltx"
SELF_STALKER_FSLTX="${MOCK_PKG}/STALKER-CoP/fsgame.ltx"
PARENT_ROOT_FSLTX="${TMP_DIR}/bundle/fsgame.ltx"
ENV_FSLTX="${TMP_DIR}/explicit/fsgame.ltx"

mkdir -p "$(dirname "${STEAM_FSLTX}")"
touch "${STEAM_FSLTX}"

out_steam="$(run_dry "${HOME_CASCADE}")"
got_fsltx="$(printf '%s\n' "${out_steam}" | sed -n 's/^OPENXRAY_FSGAME_LTX=//p')"
got_overlay="$(printf '%s\n' "${out_steam}" | sed -n 's/^OVERLAY_LINK=//p')"
got_hrtf="$(printf '%s\n' "${out_steam}" | sed -n 's/^ALSOFT_LOCAL_PATH=//p')"
assert_eq "${got_fsltx}" "${STEAM_FSLTX}" "path4-steam-with-spaces"
assert_eq "${got_hrtf}" "${MOCK_PKG}/openal/hrtf" "alsoft-local-path"
case "${got_overlay}" in
    *" "*)
        echo "FAIL [space-free-overlay]: OVERLAY_LINK contains space: '${got_overlay}'" >&2
        exit 1
        ;;
esac
if [ ! -L "${got_overlay}" ]; then
    echo "FAIL [space-free-overlay]: OVERLAY_LINK is not a symlink: '${got_overlay}'" >&2
    exit 1
fi

# Path 3 overrides Path 4
mkdir -p "$(dirname "${GAMES_FSLTX}")"
touch "${GAMES_FSLTX}"
out_games="$(run_dry "${HOME_CASCADE}")"
assert_eq "$(printf '%s\n' "${out_games}" | sed -n 's/^OPENXRAY_FSGAME_LTX=//p')" "${GAMES_FSLTX}" "path3-games"

# Path 2: ../fsgame.ltx without resources/ or levels/ must NOT shadow Path 3
touch "${PARENT_ROOT_FSLTX}"
out_parent_no_res="$(run_dry "${HOME_CASCADE}")"
assert_eq "$(printf '%s\n' "${out_parent_no_res}" | sed -n 's/^OPENXRAY_FSGAME_LTX=//p')" "${GAMES_FSLTX}" "path2-parent-without-resources-ignored"

# Path 2: ../STALKER-CoP/fsgame.ltx overrides Path 3
mkdir -p "$(dirname "${PARENT_STALKER_FSLTX}")"
touch "${PARENT_STALKER_FSLTX}"
out_parent_sub="$(run_dry "${HOME_CASCADE}")"
assert_eq "$(printf '%s\n' "${out_parent_sub}" | sed -n 's/^OPENXRAY_FSGAME_LTX=//p')" "${PARENT_STALKER_FSLTX}" "path2-parent-stalker-cop"

# Path 2: ./STALKER-CoP/fsgame.ltx overrides ../STALKER-CoP/fsgame.ltx
mkdir -p "$(dirname "${SELF_STALKER_FSLTX}")"
touch "${SELF_STALKER_FSLTX}"
out_self_sub="$(run_dry "${HOME_CASCADE}")"
assert_eq "$(printf '%s\n' "${out_self_sub}" | sed -n 's/^OPENXRAY_FSGAME_LTX=//p')" "${SELF_STALKER_FSLTX}" "path2-self-stalker-cop"

# Path 2: ../fsgame.ltx WITH ../resources overrides STALKER-CoP/
mkdir -p "${TMP_DIR}/bundle/resources"
out_parent_res="$(run_dry "${HOME_CASCADE}")"
assert_eq "$(printf '%s\n' "${out_parent_res}" | sed -n 's/^OPENXRAY_FSGAME_LTX=//p')" "${PARENT_ROOT_FSLTX}" "path2-parent-with-resources"

# Path 2: ./fsgame.ltx WITH ./resources overrides ../fsgame.ltx
mkdir -p "${MOCK_PKG}/resources"
out_self_res="$(run_dry "${HOME_CASCADE}")"
assert_eq "$(printf '%s\n' "${out_self_res}" | sed -n 's/^OPENXRAY_FSGAME_LTX=//p')" "${MOCK_PKG}/fsgame.ltx" "path2-self-with-resources"

# Path 1: $OPENXRAY_FSGAME_LTX overrides everything
mkdir -p "$(dirname "${ENV_FSLTX}")"
touch "${ENV_FSLTX}"
out_env="$(run_dry "${HOME_CASCADE}" OPENXRAY_FSGAME_LTX="${ENV_FSLTX}")"
assert_eq "$(printf '%s\n' "${out_env}" | sed -n 's/^OPENXRAY_FSGAME_LTX=//p')" "${ENV_FSLTX}" "path1-env-override"

# 3. Steam Deck 1280x800 first-launch seeding & OPENXRAY_SAFE_VIDEO=1
HOME_DECK="${TMP_DIR}/home_deck"
mkdir -p "${HOME_DECK}"
run_dry "${HOME_DECK}" OPENXRAY_FSGAME_LTX="${ENV_FSLTX}" XR_DECK_1280X800=1 >/dev/null
DECK_LTX="${HOME_DECK}/.local/share/OpenXRay/_appdata_/user.ltx"
grep -qxF "renderer renderer_sdl_gpu" "${DECK_LTX}"
grep -qxF "vid_mode 1280x800" "${DECK_LTX}"
grep -qxF "vid_window_mode st_opt_windowed_borderless" "${DECK_LTX}"
if grep -q "(60Hz)" "${DECK_LTX}"; then
    echo "FAIL [deck-seed]: vid_mode must not hardcode (60Hz)" >&2
    exit 1
fi

# Existing user.ltx overwritten safely by OPENXRAY_SAFE_VIDEO=1
cat > "${DECK_LTX}" <<'EOF'
renderer renderer_sdl_gpu
vid_mode 2560x1440 (144Hz)
vid_window_mode st_opt_fullscreen
rs_fullscreen on
EOF
run_dry "${HOME_DECK}" OPENXRAY_FSGAME_LTX="${ENV_FSLTX}" OPENXRAY_SAFE_VIDEO=1 >/dev/null
grep -qxF "vid_window_mode st_opt_windowed" "${DECK_LTX}"
grep -qxF "vid_mode 1280x800" "${DECK_LTX}"
grep -qxF "rs_fullscreen off" "${DECK_LTX}"

# user.ltx without trailing newline (and bare key without trailing space) must not concatenate/duplicate lines
printf 'vid_mode\nrs_fullscreen on' > "${DECK_LTX}"
run_dry "${HOME_DECK}" OPENXRAY_FSGAME_LTX="${ENV_FSLTX}" OPENXRAY_SAFE_VIDEO=1 >/dev/null
assert_eq "$(grep -c '^vid_mode' "${DECK_LTX}")" "1" "safe-video-no-eof-nl-vid-mode-count"
assert_eq "$(grep -c '^rs_fullscreen' "${DECK_LTX}")" "1" "safe-video-no-eof-nl-fullscreen-count"
grep -qxF "vid_window_mode st_opt_windowed" "${DECK_LTX}"
grep -qxF "vid_mode 1280x800" "${DECK_LTX}"
grep -qxF "rs_fullscreen off" "${DECK_LTX}"

# 4. Exec path passes -overlaypath (space-free symlink) and -nointro and preserves args
HOME_EXEC="${TMP_DIR}/home exec spaces"
mkdir -p "${HOME_EXEC}"
EXEC_OUT="${TMP_DIR}/xr3da_exec.out"
env -i \
    PATH="${PATH}" \
    HOME="${HOME_EXEC}" \
    OPENXRAY_FSGAME_LTX="${STEAM_FSLTX}" \
    MOCK_XR3DA_OUT="${EXEC_OUT}" \
    "${MOCK_PKG}/openxray" -extra_flag

grep -qxF "OPENXRAY_FSGAME_LTX=${STEAM_FSLTX}" "${EXEC_OUT}"
grep -qxF "ALSOFT_LOCAL_PATH=${MOCK_PKG}/openal/hrtf" "${EXEC_OUT}"
grep -qxF "ARG=-overlaypath" "${EXEC_OUT}"
grep -qxF "ARG=-nointro" "${EXEC_OUT}"
grep -qxF "ARG=-extra_flag" "${EXEC_OUT}"

echo "test_package_linux.sh: ALL PASSED"
