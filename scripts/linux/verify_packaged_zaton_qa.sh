#!/usr/bin/env bash
# Post-packaging real Zaton `save_load_cycle` gate for portable Linux tarballs.
#
# Unpacks a portable OpenXRay tarball into an ephemeral workspace, checks the
# GLIBC/GLIBCXX ABI ceiling (and optional `--dsgraph-sort-only`), stages
# read-only S.T.A.L.K.E.R.: Call of Pripyat game directories alongside the
# packaged `gamedata`, runs `save_load_cycle` under `renderer_sdl_gpu`
# (offscreen + dummy audio), and fails closed on crashes, missing QA markers,
# Lua/fatal/Vulkan/SDL_GPU errors, or lingering child processes (`ORPHANS=0`).

set -euo pipefail
export LC_ALL=C

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/../.." && pwd)"

APP_VERSION="${APP_VERSION:-dev}"
HOST_ARCH="${HOST_ARCH:-$(uname -m)}"
TARBALL="${OPENXRAY_TARBALL:-${REPO_ROOT}/dist/OpenXRay-${APP_VERSION}-Linux-${HOST_ARCH}.tar.gz}"
GAME_DIR="${OPENXRAY_GAME_DIR:-${HOME}/Games/STALKER-CoP}"
DOCKER_IMAGE="${OPENXRAY_QA_DOCKER_IMAGE:-}"
TIMEOUT_SECS="${OPENXRAY_QA_TIMEOUT:-180}"
DSGRAPH_TEST="${OPENXRAY_DSGRAPH_TEST:-}"
REQUIRE_DSGRAPH_SORT=0
ALLOW_HOST_GLIBC="${OPENXRAY_ALLOW_HOST_GLIBC:-0}"
MAX_GLIBC="${OPENXRAY_MAX_GLIBC:-2.31}"
MAX_GLIBCXX="${OPENXRAY_MAX_GLIBCXX:-3.4.28}"

usage() {
    cat <<'EOF'
Usage: verify_packaged_zaton_qa.sh [options]

Options:
  --tarball <path>         Portable tarball to verify
                           (default: dist/OpenXRay-${APP_VERSION}-Linux-${HOST_ARCH}.tar.gz)
  --game-dir <path>        S.T.A.L.K.E.R.: Call of Pripyat install directory
                           (default: $HOME/Games/STALKER-CoP)
  --docker-image <image>   Optional container image for xr_3da execution
                           (e.g. registry.gitlab.steamos.cloud/steamrt/sniper/platform:latest)
  --timeout <secs>         Hard timeout in seconds per execution (default: 180)
  --dsgraph-test <path>    Optional sdl_gpu_offscreen_test binary to run with --dsgraph-sort-only
  --require-dsgraph-sort   Fail if sdl_gpu_offscreen_test is unavailable
  --allow-host-glibc       Skip GLIBC <= 2.31 / GLIBCXX <= 3.4.28 ABI ceiling check
  -h, --help               Show this help text and exit
EOF
}

die_usage() {
    echo "ERROR: $*" >&2
    exit 2
}

while [ $# -gt 0 ]; do
    case "$1" in
        --tarball)
            [ $# -ge 2 ] || die_usage "--tarball requires a path"
            TARBALL="$2"
            shift 2
            ;;
        --game-dir)
            [ $# -ge 2 ] || die_usage "--game-dir requires a path"
            GAME_DIR="$2"
            shift 2
            ;;
        --docker-image)
            [ $# -ge 2 ] || die_usage "--docker-image requires an image name"
            DOCKER_IMAGE="$2"
            shift 2
            ;;
        --timeout)
            [ $# -ge 2 ] || die_usage "--timeout requires an integer number of seconds"
            TIMEOUT_SECS="$2"
            shift 2
            ;;
        --dsgraph-test)
            [ $# -ge 2 ] || die_usage "--dsgraph-test requires a binary path"
            DSGRAPH_TEST="$2"
            REQUIRE_DSGRAPH_SORT=1
            shift 2
            ;;
        --require-dsgraph-sort)
            REQUIRE_DSGRAPH_SORT=1
            shift
            ;;
        --allow-host-glibc)
            ALLOW_HOST_GLIBC=1
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            die_usage "unknown option '$1'"
            ;;
    esac
done

case "${TIMEOUT_SECS}" in
    ''|*[!0-9]*)
        die_usage "--timeout must be a positive integer (got '${TIMEOUT_SECS}')"
        ;;
esac
if [ "${TIMEOUT_SECS}" -lt 1 ] || [ "${TIMEOUT_SECS}" -gt 3600 ]; then
    die_usage "--timeout must be in range 1..3600 (got '${TIMEOUT_SECS}')"
fi

for tool in tar python3 mktemp; do
    if ! command -v "${tool}" >/dev/null 2>&1; then
        echo "ERROR: required tool '${tool}' not found in PATH." >&2
        exit 1
    fi
done
if [ "${ALLOW_HOST_GLIBC}" != "1" ] && ! command -v readelf >/dev/null 2>&1; then
    echo "ERROR: required tool 'readelf' not found in PATH for ABI ceiling check." >&2
    exit 1
fi
if [ -n "${DOCKER_IMAGE}" ] && ! command -v docker >/dev/null 2>&1; then
    echo "ERROR: --docker-image specified but 'docker' was not found in PATH." >&2
    exit 1
fi

abs_path() {
    python3 -c 'import os, sys; print(os.path.abspath(sys.argv[1]))' "$1"
}

TARBALL="$(abs_path "${TARBALL}")"
GAME_DIR="$(abs_path "${GAME_DIR}")"

if [ ! -f "${TARBALL}" ] || [ ! -r "${TARBALL}" ]; then
    echo "ERROR: tarball not found or unreadable: ${TARBALL}" >&2
    exit 1
fi
if [ ! -d "${GAME_DIR}" ]; then
    echo "ERROR: CoP game directory not found: ${GAME_DIR}" >&2
    exit 1
fi
if [ ! -d "${GAME_DIR}/resources" ] && [ ! -d "${GAME_DIR}/levels" ]; then
    echo "ERROR: ${GAME_DIR} does not look like a S.T.A.L.K.E.R.: Call of Pripyat install (missing resources/ and levels/)." >&2
    exit 1
fi

if [ -n "${DSGRAPH_TEST}" ]; then
    DSGRAPH_TEST="$(abs_path "${DSGRAPH_TEST}")"
    if [ ! -x "${DSGRAPH_TEST}" ]; then
        echo "ERROR: requested --dsgraph-test binary is missing or not executable: ${DSGRAPH_TEST}" >&2
        exit 1
    fi
else
    default_dsgraph="${BUILD_DIR:-${REPO_ROOT}/build/linux-release-pkg}/tests/render/sdl_gpu_offscreen_test"
    if [ -x "${default_dsgraph}" ]; then
        DSGRAPH_TEST="$(abs_path "${default_dsgraph}")"
    elif [ "${REQUIRE_DSGRAPH_SORT}" = "1" ]; then
        echo "ERROR: --require-dsgraph-sort set but sdl_gpu_offscreen_test not found at ${default_dsgraph}." >&2
        exit 1
    fi
fi

# -fsltx paths must not contain spaces or engine flag substrings (-cs, -soc, -r1, etc.).
TMP_BASE="${TMPDIR:-/tmp}"
case "${TMP_BASE}" in
    *" "*|"")
        TMP_BASE="/tmp"
        ;;
esac
if [ ! -d "${TMP_BASE}" ] || [ ! -w "${TMP_BASE}" ]; then
    TMP_BASE="/tmp"
fi

WORK_DIR="$(mktemp -d "${TMP_BASE%/}/openxray-zaton-qa.XXXXXX")"
cleanup() {
    python3 -c 'import shutil, sys; shutil.rmtree(sys.argv[1], ignore_errors=True)' "${WORK_DIR}"
}
trap cleanup EXIT INT TERM

UNPACK_DIR="${WORK_DIR}/unpack"
STAGE_DIR="${WORK_DIR}/stage"
mkdir -p "${UNPACK_DIR}" "${STAGE_DIR}/_appdata_/logs" "${STAGE_DIR}/_appdata_/savedgames" "${STAGE_DIR}/_appdata_/screenshots"

echo "==> Unpacking ${TARBALL}"
tar -xzf "${TARBALL}" -C "${UNPACK_DIR}"

PKG_DIR=""
if [ -x "${UNPACK_DIR}/xr_3da" ]; then
    PKG_DIR="${UNPACK_DIR}"
else
    for cand in "${UNPACK_DIR}"/*; do
        if [ -d "${cand}" ] && [ -x "${cand}/xr_3da" ]; then
            PKG_DIR="${cand}"
            break
        fi
    done
fi

if [ -z "${PKG_DIR}" ] || [ ! -x "${PKG_DIR}/xr_3da" ]; then
    echo "ERROR: unpacked tarball does not contain an executable xr_3da binary." >&2
    exit 1
fi
if [ ! -d "${PKG_DIR}/gamedata" ]; then
    echo "ERROR: unpacked tarball does not contain bundled gamedata/." >&2
    exit 1
fi

if [ "${ALLOW_HOST_GLIBC}" != "1" ]; then
    echo "==> Verifying ELF ABI ceiling (GLIBC <= ${MAX_GLIBC}, GLIBCXX <= ${MAX_GLIBCXX})"
    check_elf_abi_ceiling() {
        local elf="$1"
        readelf --version-info "${elf}" | awk -v elf="${elf}" -v max_glibc="${MAX_GLIBC}" -v max_glibcxx="${MAX_GLIBCXX}" '
            function ver_gt(v, lim,   a, b, n, m, i, va, vb) {
                n = split(v, a, ".")
                m = split(lim, b, ".")
                if (m > n) n = m
                for (i = 1; i <= n; i++) {
                    va = (i in a) ? a[i] + 0 : 0
                    vb = (i in b) ? b[i] + 0 : 0
                    if (va > vb) return 1
                    if (va < vb) return 0
                }
                return 0
            }
            /Version needs section/ { in_verneed = 1; next }
            in_verneed && /^[[:space:]]*0x[0-9a-f]+:[[:space:]]+Name:[[:space:]]+/ {
                for (i = 1; i <= NF; i++) {
                    if ($i == "Name:") {
                        sym = $(i + 1)
                        if (sym ~ /^GLIBC_/) {
                            ver = substr(sym, 7)
                            if (ver_gt(ver, max_glibc)) {
                                printf("ERROR: %s requires %s (> GLIBC_%s)\n", elf, sym, max_glibc) > "/dev/stderr"
                                bad = 1
                            }
                        } else if (sym ~ /^GLIBCXX_/) {
                            ver = substr(sym, 9)
                            if (ver_gt(ver, max_glibcxx)) {
                                printf("ERROR: %s requires %s (> GLIBCXX_%s)\n", elf, sym, max_glibcxx) > "/dev/stderr"
                                bad = 1
                            }
                        }
                        break
                    }
                }
            }
            END { exit bad ? 1 : 0 }
        '
    }

    check_elf_abi_ceiling "${PKG_DIR}/xr_3da"
    if [ -f "${PKG_DIR}/xrUnpack" ]; then
        check_elf_abi_ceiling "${PKG_DIR}/xrUnpack"
    fi
    if [ -d "${PKG_DIR}/lib" ]; then
        for sofile in "${PKG_DIR}/lib"/*.so*; do
            [ -f "${sofile}" ] || continue
            check_elf_abi_ceiling "${sofile}"
        done
    fi
fi

if [ -n "${DSGRAPH_TEST}" ]; then
    echo "==> Running dsgraph Strict Weak Ordering gate (${DSGRAPH_TEST} --dsgraph-sort-only)"
    dsgraph_ld="${PKG_DIR}/lib:${PKG_DIR}"
    if [ -n "${LD_LIBRARY_PATH:-}" ]; then
        dsgraph_ld="${dsgraph_ld}:${LD_LIBRARY_PATH}"
    fi
    python3 - "${DSGRAPH_TEST}" "${PKG_DIR}" "${dsgraph_ld}" "${TIMEOUT_SECS}" <<'PY'
import os, signal, subprocess, sys, time

bin_path, cwd_dir, ld_path, timeout_s = sys.argv[1], sys.argv[2], sys.argv[3], int(sys.argv[4])
env = os.environ.copy()
env["LD_LIBRARY_PATH"] = ld_path
env["SDL_VIDEODRIVER"] = "offscreen"
env["SDL_AUDIODRIVER"] = "dummy"
env["SDL_MAC_BACKGROUND_APP"] = "1"
env["CRASHREPORTER_DISABLE"] = "1"

proc = subprocess.Popen(
    [bin_path, "--dsgraph-sort-only"],
    cwd=cwd_dir,
    stdin=subprocess.DEVNULL,
    start_new_session=True,
    env=env,
)
pgid = proc.pid
rc = None
try:
    rc = proc.wait(timeout=timeout_s)
except subprocess.TimeoutExpired:
    for sig in (signal.SIGTERM, signal.SIGKILL):
        try:
            os.killpg(pgid, sig)
        except OSError:
            pass
        try:
            rc = proc.wait(timeout=5)
            break
        except subprocess.TimeoutExpired:
            pass
    sys.stderr.write("ERROR: dsgraph-sort-only timed out\n")
    sys.exit(124)

for sig in (signal.SIGTERM, signal.SIGKILL):
    try:
        os.killpg(pgid, sig)
    except OSError:
        break
    time.sleep(0.05)

if rc != 0:
    sys.stderr.write(f"ERROR: dsgraph-sort-only exited with {rc}\n")
    sys.exit(rc if rc > 0 else 1)
PY
fi

cat > "${STAGE_DIR}/fsgame.ltx" <<'EOF'
;abbreviation           = recurs|notif|  root|                  add|        ext|            description
$app_data_root$         = true|  false| $fs_root$|            _appdata_\
$arch_dir$              = false| false| $fs_root$
$game_arch_mp$          = false| false| $fs_root$|            mp\
$arch_dir_levels$       = false| false| $fs_root$|            levels\
$arch_dir_resources$    = false| false| $fs_root$|            resources\
$arch_dir_localization$ = false| false| $fs_root$|            localization\
$arch_dir_patches$      = false| true|  $fs_root$|            patches\
$game_data$             = false| true|  $fs_root$|            gamedata\
$game_ai$               = true|  false| $game_data$|          ai\
$game_spawn$            = true|  false| $game_data$|          spawns\
$game_levels$           = true|  false| $game_data$|          levels\
$game_meshes$           = true|  true|  $game_data$|          meshes\|       *.ogf;*.omf|   Game Object files
$game_anims$            = true|  true|  $game_data$|          anims\|        *.anm;*.anms|  Animation files
$game_dm$               = true|  true|  $game_data$|          meshes\|       *.dm|          Detail Model files
$game_shaders$          = true|  true|  $game_data$|          shaders\
$game_sounds$           = true|  true|  $game_data$|          sounds\
$game_textures$         = true|  true|  $game_data$|          textures\
$game_config$           = true|  false| $game_data$|          configs\
$game_weathers$         = true|  false| $game_config$|        environment\weathers
$game_weather_effects$  = true|  false| $game_config$|        environment\weather_effects
$textures$              = true|  true|  $game_data$|          textures\
$level$                 = false| false| $game_levels$
$game_scripts$          = true|  false| $game_data$|          scripts\|      *.script|      Game script files
$logs$                  = true|  false| $app_data_root$|      logs\
$screenshots$           = true|  false| $app_data_root$|      screenshots\
$game_saves$            = true|  false| $app_data_root$|      savedgames\
$downloads$             = false| false| $app_data_root$
EOF

cat > "${STAGE_DIR}/user_qa.ltx" <<'EOF'
renderer renderer_sdl_gpu
rs_always_active on
rs_fps_limit 30
keypress_on_start 0
debug_show_red_text 0
EOF
cp "${STAGE_DIR}/user_qa.ltx" "${STAGE_DIR}/_appdata_/user_qa.ltx"

if [ -z "${DOCKER_IMAGE}" ]; then
    for d in resources localization levels patches mp; do
        if [ -e "${GAME_DIR}/${d}" ]; then
            ln -sfn "${GAME_DIR}/${d}" "${STAGE_DIR}/${d}"
        fi
    done
    ln -sfn "${PKG_DIR}/gamedata" "${STAGE_DIR}/gamedata"
fi

echo "==> Running packaged Zaton save_load_cycle QA (timeout=${TIMEOUT_SECS}s${DOCKER_IMAGE:+, docker=${DOCKER_IMAGE}})"
python3 - "${PKG_DIR}" "${GAME_DIR}" "${STAGE_DIR}" "${TIMEOUT_SECS}" "${DOCKER_IMAGE}" <<'PY'
import glob
import os
import re
import shutil
import signal
import subprocess
import sys
import time

PKG_DIR, GAME_DIR, STAGE_DIR, TIMEOUT_S, DOCKER_IMAGE = (
    sys.argv[1],
    sys.argv[2],
    sys.argv[3],
    int(sys.argv[4]),
    sys.argv[5],
)

LOGS_DIR = os.path.join(STAGE_DIR, "_appdata_", "logs")
STDOUT_LOG = os.path.join(LOGS_DIR, "xr_3da.stdout")

RE_QA_START = re.compile(r"\[QA\]\s+START\s+(\S+)")
RE_QA_DONE = re.compile(r"\[QA\]\s+DONE\s+(\S+)")
RE_QA_FAIL = re.compile(r"\[QA\]\s+FAIL(?:\s+(\S+))?(.*)")
RE_ERROR_PATTERNS = [
    ("lua_error", re.compile(r"!\s*\[LUA\]|LUA error|SCRIPT RUNTIME ERROR|SCRIPT ERROR|PANIC!")),
    ("fatal_error", re.compile(r"FATAL ERROR|Assertion failed")),
    ("vk_error", re.compile(r"VK_ERROR_")),
    (
        "sdl_gpu_error",
        re.compile(
            r"\[sdl\]\[gpu\]\[(?:error|critical)\]|"
            r"\[sdl\]\[gpu\](?!\[(?:trace|verbose|debug|info|warn)\]).*(?:error|critical|fail|validation)|"
            r"\bSDL_GPU[ _:\[]+(?:error|critical|fail|validation)",
            re.I,
        ),
    ),
    (
        "sanitizer_error",
        re.compile(r"ERROR:\s+(?:AddressSanitizer|LeakSanitizer|UndefinedBehaviorSanitizer)|runtime error:"),
    ),
    (
        "shader_fallback",
        re.compile(r"fallback.*stub_default|Replacing.*stub_default|stub_default.*fallback|CreateShader.*missing", re.I),
    ),
]


def find_pgid_orphans(pgid):
    orphans = []
    proc_root = "/proc"
    if os.path.isdir(proc_root):
        for entry in os.listdir(proc_root):
            if not entry.isdigit():
                continue
            pid = int(entry)
            try:
                with open(os.path.join(proc_root, entry, "stat"), "r", encoding="ascii", errors="replace") as fh:
                    stat_line = fh.read()
                rparen = stat_line.rfind(")")
                if rparen == -1:
                    continue
                fields = stat_line[rparen + 2 :].split()
                state = fields[0]
                proc_pgid = int(fields[2])
                if proc_pgid == pgid and state != "Z":
                    comm = stat_line[stat_line.find("(") + 1 : rparen]
                    orphans.append((pid, comm))
            except (OSError, ValueError, IndexError):
                continue
        return orphans

    try:
        out = subprocess.check_output(["ps", "-eo", "pid=,pgid=,stat=,comm="], text=True)
        for line in out.splitlines():
            parts = line.split(None, 3)
            if len(parts) < 4:
                continue
            pid, proc_pgid, state, comm = int(parts[0]), int(parts[1]), parts[2], parts[3]
            if proc_pgid == pgid and not state.startswith("Z"):
                orphans.append((pid, comm))
    except Exception:
        pass
    return orphans


def kill_group(pgid, proc=None, container_name=None):
    for sig, wait_s in ((signal.SIGTERM, 5), (signal.SIGKILL, 5)):
        try:
            os.killpg(pgid, sig)
        except OSError:
            pass
        if proc is not None:
            try:
                proc.wait(timeout=wait_s)
                break
            except subprocess.TimeoutExpired:
                pass
    if container_name:
        subprocess.run(
            ["docker", "rm", "-f", container_name],
            stdin=subprocess.DEVNULL,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            check=False,
        )


def read_all_logs():
    lines = []
    files = sorted(glob.glob(os.path.join(LOGS_DIR, "*.log")))
    if os.path.isfile(STDOUT_LOG):
        files.append(STDOUT_LOG)
    for path in files:
        with open(path, "rb") as fh:
            lines.extend(fh.read().decode("utf-8", errors="replace").splitlines())
    return lines, files


container_name = None
if DOCKER_IMAGE:
    container_name = f"openxray-zaton-qa-{os.getpid()}-{int(time.time())}"
    container_cmd = (
        "set -eu; "
        "for d in resources localization levels patches mp; do "
        "  if [ -e \"/game/$d\" ]; then ln -sfn \"/game/$d\" \"/qa/$d\"; fi; "
        "done; "
        "ln -sfn /opt/openxray/gamedata /qa/gamedata; "
        "if [ -d /opt/openxray/openal/hrtf ]; then export ALSOFT_LOCAL_PATH=/opt/openxray/openal/hrtf; fi; "
        "cd /qa; "
        "exec /opt/openxray/xr_3da "
        "-platform linux -renderer renderer_sdl_gpu "
        "-nosplash -nointro -nosound -silent_error_mode -force_flushlog -i "
        "-fsltx /qa/fsgame.ltx -ltx user_qa.ltx "
        "-qa save_load_cycle "
        "-start 'server(all/single/alife/new)' 'client(localhost)'"
    )
    argv = [
        "docker", "run", "--rm", "--init",
        "--name", container_name,
        "--user", f"{os.getuid()}:{os.getgid()}",
        "-v", f"{PKG_DIR}:/opt/openxray:ro",
        "-v", f"{GAME_DIR}:/game:ro",
        "-v", f"{STAGE_DIR}:/qa:rw",
        "-e", "HOME=/qa",
        "-e", "SDL_VIDEODRIVER=offscreen",
        "-e", "SDL_AUDIODRIVER=dummy",
        "-e", "SDL_MAC_BACKGROUND_APP=1",
        "-e", "CRASHREPORTER_DISABLE=1",
    ]
    for opt_var in ("XR_SDL_GPU_VALIDATION", "VK_ICD_FILENAMES", "VK_DRIVER_FILES"):
        if os.environ.get(opt_var):
            argv.extend(["-e", f"{opt_var}={os.environ[opt_var]}"])
    argv.extend([DOCKER_IMAGE, "/bin/sh", "-c", container_cmd])
    run_env = os.environ.copy()
    run_cwd = STAGE_DIR
else:
    argv = [
        os.path.join(PKG_DIR, "xr_3da"),
        "-platform", "linux",
        "-renderer", "renderer_sdl_gpu",
        "-nosplash",
        "-nointro",
        "-nosound",
        "-silent_error_mode",
        "-force_flushlog",
        "-i",
        "-fsltx", os.path.join(STAGE_DIR, "fsgame.ltx"),
        "-ltx", "user_qa.ltx",
        "-qa", "save_load_cycle",
        "-start", "server(all/single/alife/new)", "client(localhost)",
    ]
    run_env = os.environ.copy()
    run_env["SDL_AUDIODRIVER"] = "dummy"
    run_env["SDL_MAC_BACKGROUND_APP"] = "1"
    run_env["CRASHREPORTER_DISABLE"] = "1"
    nvidia_dev = run_env.get("XR_DEV_NVIDIA_DEV_PATH", "/dev/nvidia0")
    icd = (run_env.get("VK_ICD_FILENAMES", "") + ":" + run_env.get("VK_DRIVER_FILES", "")).lower()
    xvfb = shutil.which("xvfb-run")
    needs_xvfb = (
        not run_env.get("DISPLAY")
        and not run_env.get("WAYLAND_DISPLAY")
        and os.path.exists(nvidia_dev)
        and "lvp_icd" not in icd
    )
    if needs_xvfb and xvfb:
        run_env["SDL_VIDEODRIVER"] = "x11"
        argv = [
            xvfb, "-a", "-s",
            "-screen 0 1920x1080x24 +extension GLX +render -noreset",
            *argv,
        ]
    else:
        if needs_xvfb and not xvfb:
            sys.stderr.write(
                "warning: headless NVIDIA detected (%s) without xvfb-run; "
                "falling back to SDL_VIDEODRIVER=offscreen\n" % nvidia_dev
            )
        run_env["SDL_VIDEODRIVER"] = "offscreen"
    hrtf_dir = os.path.join(PKG_DIR, "openal", "hrtf")
    if os.path.isdir(hrtf_dir):
        run_env["ALSOFT_LOCAL_PATH"] = hrtf_dir
    run_cwd = STAGE_DIR

timed_out = False
exit_code = None
proc = None
pgid = None

try:
    with open(STDOUT_LOG, "wb") as out_fh:
        proc = subprocess.Popen(
            argv,
            cwd=run_cwd,
            stdin=subprocess.DEVNULL,
            stdout=out_fh,
            stderr=subprocess.STDOUT,
            start_new_session=True,
            env=run_env,
        )
        pgid = proc.pid
        t0 = time.monotonic()
        while True:
            rc = proc.poll()
            if rc is not None:
                exit_code = rc
                break
            if time.monotonic() - t0 >= TIMEOUT_S:
                timed_out = True
                kill_group(pgid, proc=proc, container_name=container_name)
                exit_code = proc.returncode
                break
            time.sleep(0.1)
finally:
    if pgid is not None:
        orphans = find_pgid_orphans(pgid)
        if orphans:
            kill_group(pgid, proc=proc, container_name=container_name)
            time.sleep(0.1)
            orphans_after = find_pgid_orphans(pgid)
        else:
            orphans_after = []
    else:
        orphans = []
        orphans_after = []

lines, log_files = read_all_logs()
saw_start = False
saw_done = False
failures = []
seen = set()

def add_fail(msg):
    if msg not in seen:
        seen.add(msg)
        failures.append(msg)

if timed_out:
    add_fail(f"timed_out after {TIMEOUT_S}s")
elif exit_code != 0:
    add_fail(f"non_zero_exit:{exit_code}")

if orphans:
    add_fail(f"orphans_detected:{orphans} (remaining={orphans_after})")

for line in lines:
    m_start = RE_QA_START.search(line)
    if m_start and m_start.group(1) == "save_load_cycle":
        saw_start = True
    m_done = RE_QA_DONE.search(line)
    if m_done and m_done.group(1) == "save_load_cycle":
        saw_done = True
    if RE_QA_FAIL.search(line):
        add_fail(f"qa_fail: {line.strip()}")
    for kind, pat in RE_ERROR_PATTERNS:
        if pat.search(line):
            add_fail(f"{kind}: {line.strip()}")

if not saw_start:
    add_fail("missing [QA] START save_load_cycle")
if not saw_done:
    add_fail("missing [QA] DONE save_load_cycle")

orphan_count = len(orphans)
sys.stdout.write(f"ORPHANS={orphan_count}\n")
sys.stdout.write(f"LOG_FILES={len(log_files)}\n")

if failures:
    sys.stderr.write("ERROR: packaged Zaton save_load_cycle QA failed:\n")
    for f in failures:
        sys.stderr.write(f"  - {f}\n")
    sys.stderr.write("--- log tail (last 30 lines) ---\n")
    for tail_line in lines[-30:]:
        sys.stderr.write(f"  {tail_line[:300]}\n")
    sys.exit(1)

sys.stdout.write("ZATON_PACKAGED_QA_OK\n")
PY
