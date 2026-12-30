#!/usr/bin/env bash
# Deterministic 1-to-1 unit test for scripts/linux/package_linux.sh and the
# generated portable `openxray` launcher script.

set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
PKG_SCRIPT="${REPO_ROOT}/scripts/linux/package_linux.sh"
ZATON_QA_SCRIPT="${REPO_ROOT}/scripts/linux/verify_packaged_zaton_qa.sh"

echo "==> Checking syntax of scripts/linux/package_linux.sh and verify_packaged_zaton_qa.sh"
bash -n "${PKG_SCRIPT}"
bash -n "${ZATON_QA_SCRIPT}"
if [ ! -x "${ZATON_QA_SCRIPT}" ]; then
    echo "FAIL [executable]: ${ZATON_QA_SCRIPT} must be executable" >&2
    exit 1
fi
if grep -nE 'rm[[:space:]]+-rf\b' "${ZATON_QA_SCRIPT}"; then
    echo "FAIL [no-rm-rf]: ${ZATON_QA_SCRIPT} must not use rm -rf" >&2
    exit 1
fi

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
    python3 -c 'import shutil, sys; shutil.rmtree(sys.argv[1], ignore_errors=True)' "${TMP_DIR}"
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

echo "==> Testing package_linux.sh Zaton QA hook CLI & verify_packaged_zaton_qa.sh"
assert_fails() {
    local label="$1"
    local expected_substr="$2"
    shift 2
    local out rc
    set +e
    out="$("$@" 2>&1)"
    rc=$?
    set -e
    if [ "${rc}" -eq 0 ]; then
        echo "FAIL [${label}]: expected non-zero exit, got 0 (output: ${out})" >&2
        exit 1
    fi
    if [ -n "${expected_substr}" ] && ! printf '%s\n' "${out}" | grep -qF -- "${expected_substr}"; then
        echo "FAIL [${label}]: expected '${expected_substr}' in output, got: ${out}" >&2
        exit 1
    fi
}

# package_linux.sh --help & invalid flag checks
pkg_help="$("${PKG_SCRIPT}" --help)"
printf '%s\n' "${pkg_help}" | grep -qF -- "--verify-zaton-qa"
assert_fails "pkg-unknown-flag" "unknown option" "${PKG_SCRIPT}" --bogus-flag
assert_fails "pkg-invalid-verify-env" "invalid OPENXRAY_VERIFY_ZATON_QA" \
    env OPENXRAY_VERIFY_ZATON_QA=invalid_mode SKIP_BUILD=1 "${PKG_SCRIPT}"
assert_fails "pkg-zaton-bad-timeout" "--qa-timeout must be a positive integer" \
    env SKIP_BUILD=1 "${PKG_SCRIPT}" --verify-zaton-qa --qa-timeout bad
assert_fails "pkg-zaton-missing-game-dir" "CoP game directory not found" \
    env SKIP_BUILD=1 "${PKG_SCRIPT}" --verify-zaton-qa --game-dir "${TMP_DIR}/no_such_cop"

# verify_packaged_zaton_qa.sh CLI & input validation
qa_help="$("${ZATON_QA_SCRIPT}" --help)"
printf '%s\n' "${qa_help}" | grep -qF -- "--tarball"
printf '%s\n' "${qa_help}" | grep -qF -- "--game-dir"
printf '%s\n' "${qa_help}" | grep -qF -- "--docker-image"
printf '%s\n' "${qa_help}" | grep -qF -- "--timeout"
assert_fails "zaton-unknown-flag" "unknown option" "${ZATON_QA_SCRIPT}" --bogus-flag
assert_fails "zaton-missing-tarball-val" "--tarball requires" "${ZATON_QA_SCRIPT}" --tarball
assert_fails "zaton-bad-timeout-alpha" "--timeout must be a positive integer" "${ZATON_QA_SCRIPT}" --timeout abc
assert_fails "zaton-bad-timeout-zero" "--timeout must be in range 1..3600" "${ZATON_QA_SCRIPT}" --timeout 0

MOCK_COP_EMPTY="${TMP_DIR}/mock_cop_empty"
MOCK_COP="${TMP_DIR}/mock_cop"
mkdir -p "${MOCK_COP_EMPTY}" "${MOCK_COP}/resources" "${MOCK_COP}/levels" "${MOCK_COP}/localization"

QA_STAGE_PKG="${TMP_DIR}/qa_pkg_src/OpenXRay-test-Linux-x86_64"
mkdir -p "${QA_STAGE_PKG}/lib" "${QA_STAGE_PKG}/gamedata/shaders/gpu" "${QA_STAGE_PKG}/openal/hrtf"
touch "${QA_STAGE_PKG}/lib/libSDL3.so.0"
touch "${QA_STAGE_PKG}/gamedata/shaders/gpu/variants.ltx"
touch "${QA_STAGE_PKG}/openal/hrtf/default-44100.mhr"

cat > "${QA_STAGE_PKG}/xrUnpack" <<'EOF'
#!/usr/bin/env bash
echo "Usage: xrUnpack <archive>" >&2
exit 1
EOF
chmod +x "${QA_STAGE_PKG}/xrUnpack"

cat > "${QA_STAGE_PKG}/xr_3da" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail

mode="${MOCK_QA_MODE:-ok}"
if [ -n "${MOCK_QA_CAPTURE:-}" ]; then
    {
        printf 'PWD=%s\n' "${PWD}"
        printf 'SDL_VIDEODRIVER=%s\n' "${SDL_VIDEODRIVER:-}"
        printf 'SDL_AUDIODRIVER=%s\n' "${SDL_AUDIODRIVER:-}"
        printf 'SDL_MAC_BACKGROUND_APP=%s\n' "${SDL_MAC_BACKGROUND_APP:-}"
        printf 'CRASHREPORTER_DISABLE=%s\n' "${CRASHREPORTER_DISABLE:-}"
        printf 'ALSOFT_LOCAL_PATH=%s\n' "${ALSOFT_LOCAL_PATH:-}"
        printf 'ARGS=%s\n' "$*"
        printf 'HAS_RESOURCES=%s\n' "$([ -d resources ] && echo 1 || echo 0)"
        printf 'HAS_GAMEDATA=%s\n' "$([ -f gamedata/shaders/gpu/variants.ltx ] && echo 1 || echo 0)"
        cat user_qa.ltx
    } > "${MOCK_QA_CAPTURE}"
fi

mkdir -p _appdata_/logs
log_file="_appdata_/logs/xray_mock.log"

case "${mode}" in
    ok)
        printf '[QA] START save_load_cycle\n'
        # Emit invalid UTF-8 / CP1251 bytes into engine log to verify errors="replace".
        printf 'CP1251 sample: \xd2\xe5\xf1\xf2\n' > "${log_file}"
        printf '[QA] DONE save_load_cycle\n' >> "${log_file}"
        exit 0
        ;;
    missing_start)
        printf '[QA] DONE save_load_cycle\n'
        exit 0
        ;;
    missing_done)
        printf '[QA] START save_load_cycle\n'
        exit 0
        ;;
    qa_fail)
        printf '[QA] START save_load_cycle\n'
        printf '[QA] FAIL save_load_cycle state mismatch\n'
        printf '[QA] DONE save_load_cycle\n'
        exit 0
        ;;
    lua_error)
        printf '[QA] START save_load_cycle\n'
        printf '\xd2\xe5\xf1\xf2 LUA error: xr_qa_bot.script:10: bad arg\n' > "${log_file}"
        printf '[QA] DONE save_load_cycle\n'
        exit 0
        ;;
    fatal_error)
        printf '[QA] START save_load_cycle\n'
        printf 'FATAL ERROR: Unhandled exception\n' > "${log_file}"
        printf '[QA] DONE save_load_cycle\n'
        exit 0
        ;;
    vk_error)
        printf '[QA] START save_load_cycle\n'
        printf 'VK_ERROR_DEVICE_LOST during queue submit\n'
        printf '[QA] DONE save_load_cycle\n'
        exit 0
        ;;
    sdl_gpu_error)
        printf '[QA] START save_load_cycle\n'
        printf '[sdl][gpu][error] pipeline creation failed\n'
        printf '[QA] DONE save_load_cycle\n'
        exit 0
        ;;
    nonzero_exit)
        printf '[QA] START save_load_cycle\n'
        printf '[QA] DONE save_load_cycle\n'
        exit 139
        ;;
    orphan_exit0)
        printf '[QA] START save_load_cycle\n'
        printf '[QA] DONE save_load_cycle\n'
        sleep 15 >/dev/null 2>&1 &
        exit 0
        ;;
    timeout)
        printf '[QA] START save_load_cycle\n'
        sleep 15 >/dev/null 2>&1 &
        wait
        exit 0
        ;;
    *)
        echo "unknown MOCK_QA_MODE=${mode}" >&2
        exit 99
        ;;
esac
EOF
chmod +x "${QA_STAGE_PKG}/xr_3da"

MOCK_TARBALL="${TMP_DIR}/OpenXRay-test-Linux-x86_64.tar.gz"
tar -czf "${MOCK_TARBALL}" -C "${TMP_DIR}/qa_pkg_src" "OpenXRay-test-Linux-x86_64"

assert_fails "zaton-missing-tarball-file" "tarball not found" \
    "${ZATON_QA_SCRIPT}" --tarball "${TMP_DIR}/does_not_exist.tar.gz" --game-dir "${MOCK_COP}" --allow-host-glibc
assert_fails "zaton-missing-game-dir" "game directory not found" \
    "${ZATON_QA_SCRIPT}" --tarball "${MOCK_TARBALL}" --game-dir "${TMP_DIR}/no_such_cop" --allow-host-glibc
assert_fails "zaton-empty-game-dir" "does not look like a S.T.A.L.K.E.R." \
    "${ZATON_QA_SCRIPT}" --tarball "${MOCK_TARBALL}" --game-dir "${MOCK_COP_EMPTY}" --allow-host-glibc
assert_fails "zaton-missing-dsgraph-bin" "dsgraph-test binary is missing" \
    "${ZATON_QA_SCRIPT}" --tarball "${MOCK_TARBALL}" --game-dir "${MOCK_COP}" --dsgraph-test "${TMP_DIR}/no_dsgraph" --allow-host-glibc

# Fake readelf tests for GLIBC <= 2.31 / GLIBCXX <= 3.4.28 ceiling
FAKE_BIN="${TMP_DIR}/fake_bin"
mkdir -p "${FAKE_BIN}"
cat > "${FAKE_BIN}/readelf" <<'EOF'
#!/usr/bin/env bash
cat <<OUT
Version needs section '.gnu.version_r' contains 2 entries:
  0x0010:   Name: ${FAKE_GLIBC_SYM:-GLIBC_2.31}  Flags: none  Version: 2
  0x0020:   Name: ${FAKE_GLIBCXX_SYM:-GLIBCXX_3.4.28}  Flags: none  Version: 3
OUT
EOF
chmod +x "${FAKE_BIN}/readelf"

assert_fails "zaton-abi-glibc-fail" "> GLIBC_2.31" \
    env PATH="${FAKE_BIN}:${PATH}" FAKE_GLIBC_SYM="GLIBC_2.34" \
    "${ZATON_QA_SCRIPT}" --tarball "${MOCK_TARBALL}" --game-dir "${MOCK_COP}"
assert_fails "zaton-abi-glibcxx-fail" "> GLIBCXX_3.4.28" \
    env PATH="${FAKE_BIN}:${PATH}" FAKE_GLIBCXX_SYM="GLIBCXX_3.4.30" \
    "${ZATON_QA_SCRIPT}" --tarball "${MOCK_TARBALL}" --game-dir "${MOCK_COP}"

# Mock dsgraph_test pass & fail
DSGRAPH_OK="${TMP_DIR}/dsgraph_ok.sh"
DSGRAPH_FAIL="${TMP_DIR}/dsgraph_fail.sh"
cat > "${DSGRAPH_OK}" <<'EOF'
#!/usr/bin/env bash
[ "${1:-}" = "--dsgraph-sort-only" ] || exit 2
exit 0
EOF
cat > "${DSGRAPH_FAIL}" <<'EOF'
#!/usr/bin/env bash
exit 1
EOF
chmod +x "${DSGRAPH_OK}" "${DSGRAPH_FAIL}"

assert_fails "zaton-dsgraph-fail" "dsgraph-sort-only exited with 1" \
    "${ZATON_QA_SCRIPT}" --tarball "${MOCK_TARBALL}" --game-dir "${MOCK_COP}" --dsgraph-test "${DSGRAPH_FAIL}" --allow-host-glibc

# Happy path (with compliant fake readelf + dsgraph-test + CP1251 bytes in log)
QA_CAPTURE="${TMP_DIR}/qa_capture.txt"
ok_out="$(
    PATH="${FAKE_BIN}:${PATH}" \
    MOCK_QA_MODE=ok \
    MOCK_QA_CAPTURE="${QA_CAPTURE}" \
    "${ZATON_QA_SCRIPT}" \
        --tarball "${MOCK_TARBALL}" \
        --game-dir "${MOCK_COP}" \
        --dsgraph-test "${DSGRAPH_OK}"
)"
printf '%s\n' "${ok_out}" | grep -qxF "ORPHANS=0"
printf '%s\n' "${ok_out}" | grep -qxF "ZATON_PACKAGED_QA_OK"
grep -qxF "SDL_VIDEODRIVER=offscreen" "${QA_CAPTURE}"
grep -qxF "SDL_AUDIODRIVER=dummy" "${QA_CAPTURE}"
grep -qxF "SDL_MAC_BACKGROUND_APP=1" "${QA_CAPTURE}"
grep -qxF "CRASHREPORTER_DISABLE=1" "${QA_CAPTURE}"
grep -qxF "HAS_RESOURCES=1" "${QA_CAPTURE}"
grep -qxF "HAS_GAMEDATA=1" "${QA_CAPTURE}"
grep -qxF "renderer renderer_sdl_gpu" "${QA_CAPTURE}"
grep -qxF "rs_always_active on" "${QA_CAPTURE}"
grep -qxF "rs_fps_limit 30" "${QA_CAPTURE}"
grep -qF -- "-platform linux -renderer renderer_sdl_gpu -nosplash -nointro -nosound -silent_error_mode -force_flushlog -i -fsltx" "${QA_CAPTURE}"
grep -qF -- "-ltx user_qa.ltx -qa save_load_cycle -start server(all/single/alife/new) client(localhost)" "${QA_CAPTURE}"

# Fail-closed log/exit/orphan/timeout checks
for fail_mode in missing_start missing_done qa_fail lua_error fatal_error vk_error sdl_gpu_error nonzero_exit orphan_exit0; do
    assert_fails "zaton-fail-${fail_mode}" "packaged Zaton save_load_cycle QA failed" \
        env MOCK_QA_MODE="${fail_mode}" \
        "${ZATON_QA_SCRIPT}" --tarball "${MOCK_TARBALL}" --game-dir "${MOCK_COP}" --allow-host-glibc
done

assert_fails "zaton-timeout" "timed_out after 1s" \
    env MOCK_QA_MODE=timeout \
    "${ZATON_QA_SCRIPT}" --tarball "${MOCK_TARBALL}" --game-dir "${MOCK_COP}" --timeout 1 --allow-host-glibc

# Mock docker execution test
DOCKER_CAPTURE="${TMP_DIR}/docker_capture.txt"
cat > "${FAKE_BIN}/docker" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
if [ "${1:-}" = "rm" ]; then
    exit 0
fi
printf 'DOCKER_ARGS=%s\n' "$*" > "${MOCK_DOCKER_CAPTURE}"
qa_mount=""
prev=""
for arg in "$@"; do
    if [ "${prev}" = "-v" ]; then
        case "${arg}" in
            *:/qa:rw) qa_mount="${arg%%:/qa:rw}" ;;
        esac
    fi
    prev="${arg}"
done
mkdir -p "${qa_mount}/_appdata_/logs"
printf '[QA] START save_load_cycle\n'
printf '[QA] DONE save_load_cycle\n' > "${qa_mount}/_appdata_/logs/xray_docker.log"
exit 0
EOF
chmod +x "${FAKE_BIN}/docker"

docker_out="$(
    PATH="${FAKE_BIN}:${PATH}" \
    MOCK_DOCKER_CAPTURE="${DOCKER_CAPTURE}" \
    "${ZATON_QA_SCRIPT}" \
        --tarball "${MOCK_TARBALL}" \
        --game-dir "${MOCK_COP}" \
        --docker-image "registry.gitlab.steamos.cloud/steamrt/sniper/platform:latest"
)"
printf '%s\n' "${docker_out}" | grep -qxF "ORPHANS=0"
printf '%s\n' "${docker_out}" | grep -qxF "ZATON_PACKAGED_QA_OK"
grep -qF -- "--rm --init" "${DOCKER_CAPTURE}"
grep -qF -- ":/opt/openxray:ro" "${DOCKER_CAPTURE}"
grep -qF -- ":/game:ro" "${DOCKER_CAPTURE}"
grep -qF -- ":/qa:rw" "${DOCKER_CAPTURE}"
grep -qF -- "SDL_VIDEODRIVER=offscreen" "${DOCKER_CAPTURE}"
grep -qF -- "registry.gitlab.steamos.cloud/steamrt/sniper/platform:latest" "${DOCKER_CAPTURE}"

echo "test_package_linux.sh: ALL PASSED"
