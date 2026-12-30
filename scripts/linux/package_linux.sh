#!/usr/bin/env bash
# Package a built Linux x86_64 OpenXRay Release binary + runtime shared libraries
# into a portable tarball and split debug symbol archive.
#
# Reads inputs from environment (defaults match CMakePresets.json):
#   APP_VERSION              version string for archive & XRAY_FORK_VERSION (default: dev)
#   OUTPUT_SUBDIR            bin/<arch>/<subdir> isolation (default: ReleasePkg)
#   HOST_ARCH                target architecture (default: $(uname -m))
#   BUILD_DIR                CMake build directory (default: <repo>/build/linux-release-pkg)
#   SKIP_BUILD               1 = skip cmake configure/build, package existing binaries (default: 0)
#   OPENXRAY_ALLOW_HOST_GLIBC 1 = skip GLIBC <= 2.31 / GLIBCXX <= 3.4.28 check (default: 0)
#   OPENXRAY_MAX_GLIBC        max required GLIBC symbol version (default: 2.31; Ubuntu 22.04+ & Steam Runtime Sniper)
#   OPENXRAY_MAX_GLIBCXX      max required GLIBCXX symbol version (default: 3.4.28; Ubuntu 22.04+ & Steam Runtime Sniper)
#   OPENXRAY_VERIFY_ZATON_QA  1 = run verify_packaged_zaton_qa.sh after tarball verification;
#                             auto = run if CoP assets exist; 0 = skip (default: 0)
#   OPENXRAY_GAME_DIR         S.T.A.L.K.E.R.: Call of Pripyat path for Zaton QA (default: $HOME/Games/STALKER-CoP)
#   OPENXRAY_QA_DOCKER_IMAGE  optional container image passed to verify_packaged_zaton_qa.sh
#   OPENXRAY_QA_TIMEOUT       timeout in seconds for Zaton QA (default: 180)
#   JOBS                     parallel build jobs, or "auto" (default) to attach a
#                            node-ctl jobserver FIFO when Ninja >= 1.12 (else nproc)
#   NODE_CTL_JOBSERVER_FIFO  optional POSIX jobserver FIFO path; Docker callers can
#                            bind-mount -v <fifo>:/run/hal-jobserver.fifo
#
# Outputs:
#   dist/OpenXRay-${APP_VERSION}-Linux-${HOST_ARCH}.tar.gz
#   dist/OpenXRay-${APP_VERSION}-Linux-${HOST_ARCH}-debug-symbols.tar.zst

set -euo pipefail
export LC_ALL=C

APP_VERSION="${APP_VERSION:-dev}"
OUTPUT_SUBDIR="${OUTPUT_SUBDIR:-ReleasePkg}"
HOST_ARCH="${HOST_ARCH:-$(uname -m)}"
REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
BUILD_DIR="${BUILD_DIR:-${REPO_ROOT}/build/linux-release-pkg}"
SKIP_BUILD="${SKIP_BUILD:-0}"
OPENXRAY_ALLOW_HOST_GLIBC="${OPENXRAY_ALLOW_HOST_GLIBC:-0}"
MAX_GLIBC="${OPENXRAY_MAX_GLIBC:-2.31}"
MAX_GLIBCXX="${OPENXRAY_MAX_GLIBCXX:-3.4.28}"
OPENXRAY_VERIFY_ZATON_QA="${OPENXRAY_VERIFY_ZATON_QA:-0}"
OPENXRAY_GAME_DIR="${OPENXRAY_GAME_DIR:-${HOME}/Games/STALKER-CoP}"
OPENXRAY_QA_DOCKER_IMAGE="${OPENXRAY_QA_DOCKER_IMAGE:-}"
OPENXRAY_QA_TIMEOUT="${OPENXRAY_QA_TIMEOUT:-180}"
JOBS="${JOBS:-auto}"

usage() {
    cat <<'EOF'
Usage: package_linux.sh [options]

Options:
  --verify-zaton-qa        Run verify_packaged_zaton_qa.sh after tarball smoke
                           (equivalent to OPENXRAY_VERIFY_ZATON_QA=1)
  --game-dir <path>        S.T.A.L.K.E.R.: Call of Pripyat path for Zaton QA
  --docker-image <image>   Optional container image for Zaton QA
  --qa-timeout <secs>      Timeout in seconds for Zaton QA (default: 180)
  -h, --help               Show this help text and exit
EOF
}

while [ $# -gt 0 ]; do
    case "$1" in
        --verify-zaton-qa)
            OPENXRAY_VERIFY_ZATON_QA=1
            shift
            ;;
        --game-dir)
            [ $# -ge 2 ] || { echo "ERROR: --game-dir requires a path" >&2; exit 2; }
            OPENXRAY_GAME_DIR="$2"
            shift 2
            ;;
        --docker-image)
            [ $# -ge 2 ] || { echo "ERROR: --docker-image requires an image name" >&2; exit 2; }
            OPENXRAY_QA_DOCKER_IMAGE="$2"
            shift 2
            ;;
        --qa-timeout)
            [ $# -ge 2 ] || { echo "ERROR: --qa-timeout requires seconds" >&2; exit 2; }
            OPENXRAY_QA_TIMEOUT="$2"
            shift 2
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            echo "ERROR: unknown option '$1'" >&2
            exit 2
            ;;
    esac
done

case "${OPENXRAY_VERIFY_ZATON_QA}" in
    0|false|no|""|1|true|yes|auto)
        ;;
    *)
        echo "ERROR: invalid OPENXRAY_VERIFY_ZATON_QA='${OPENXRAY_VERIFY_ZATON_QA}' (expected 0, 1, or auto)." >&2
        exit 2
        ;;
esac

case "${OPENXRAY_VERIFY_ZATON_QA}" in
    1|true|yes)
        case "${OPENXRAY_QA_TIMEOUT}" in
            ''|*[!0-9]*)
                echo "ERROR: --qa-timeout must be a positive integer (got '${OPENXRAY_QA_TIMEOUT}')" >&2
                exit 2
                ;;
        esac
        if [ "${OPENXRAY_QA_TIMEOUT}" -lt 1 ] || [ "${OPENXRAY_QA_TIMEOUT}" -gt 3600 ]; then
            echo "ERROR: --qa-timeout must be in range 1..3600 (got '${OPENXRAY_QA_TIMEOUT}')" >&2
            exit 2
        fi
        if [ ! -d "${OPENXRAY_GAME_DIR}" ]; then
            echo "ERROR: CoP game directory not found for --verify-zaton-qa: ${OPENXRAY_GAME_DIR}" >&2
            exit 1
        fi
        ;;
esac

ninja_supports_jobserver() {
    command -v ninja >/dev/null 2>&1 || return 1
    local ver maj rest min
    ver="$(ninja --version 2>/dev/null || echo 0.0)"
    maj="${ver%%.*}"
    rest="${ver#*.}"
    min="${rest%%.*}"
    maj="${maj%%[!0-9]*}"
    min="${min%%[!0-9]*}"
    [ -n "${maj}" ] && [ -n "${min}" ] || return 1
    [ "${maj}" -gt 1 ] || { [ "${maj}" -eq 1 ] && [ "${min}" -ge 12 ]; }
}

find_jobserver_fifo() {
    local cand
    for cand in \
        "${NODE_CTL_JOBSERVER_FIFO:-}" \
        "/run/hal-jobserver.fifo" \
        "${XDG_STATE_HOME:-${HOME}/.local/state}/node-ctl/jobserver.fifo"; do
        if [ -n "${cand}" ] && [ -p "${cand}" ]; then
            printf '%s\n' "${cand}"
            return 0
        fi
    done
    return 1
}

SRC_DIR="${REPO_ROOT}/bin/${HOST_ARCH}/${OUTPUT_SUBDIR}"
DIST_DIR="${REPO_ROOT}/dist"
PKG_STEM="OpenXRay-${APP_VERSION}-Linux-${HOST_ARCH}"
PKG_DIR="${DIST_DIR}/${PKG_STEM}"
LIB_DIR="${PKG_DIR}/lib"
DBG_DIR="${DIST_DIR}/${PKG_STEM}-debug-symbols"
TARBALL_PATH="${DIST_DIR}/${PKG_STEM}.tar.gz"
DBGSYM_PATH="${DIST_DIR}/${PKG_STEM}-debug-symbols.tar.zst"

required_tools=(patchelf readelf objcopy strip zstd tar ldd objdump)
if [ "${SKIP_BUILD}" != "1" ]; then
    required_tools+=(cmake)
fi
for tool in "${required_tools[@]}"; do
    if ! command -v "${tool}" >/dev/null 2>&1; then
        echo "ERROR: required tool '${tool}' not found in PATH." >&2
        exit 1
    fi
done

if [ "${SKIP_BUILD}" != "1" ]; then
    echo "==> Configuring linux-release (${BUILD_DIR}, output subdir=${OUTPUT_SUBDIR})"
    cmake_args=(
        --preset linux-release
        -B "${BUILD_DIR}"
        -DXRAY_OUTPUT_SUBDIR="${OUTPUT_SUBDIR}"
        -DXRAY_SDL3_SHARED=ON
        -DXRAY_SDL3_FORCE_FETCH=ON
        -DMEMORY_ALLOCATOR=standard
        -DXRAY_FORK_VERSION="${APP_VERSION}"
        "-DCMAKE_C_FLAGS_RELEASE=-O3 -g -DNDEBUG -fstack-protector-strong"
        "-DCMAKE_CXX_FLAGS_RELEASE=-O3 -g -DNDEBUG -fstack-protector-strong -Xclang -fno-pch-timestamp"
    )
    if [ -n "${OPENXRAY_LINUX_DEPS_PREFIX:-}" ] && [ -d "${OPENXRAY_LINUX_DEPS_PREFIX}" ]; then
        cmake_args+=("-DCMAKE_PREFIX_PATH=${OPENXRAY_LINUX_DEPS_PREFIX}")
    fi

    (cd "${REPO_ROOT}" && cmake "${cmake_args[@]}")
    build_parallel_args=()
    use_jobserver=0
    if [ "${JOBS}" = "auto" ] && ninja_supports_jobserver; then
        case " ${MAKEFLAGS:-} " in
            *"--jobserver-auth="*)
                use_jobserver=1
                ;;
            *)
                if fifo_path="$(find_jobserver_fifo)"; then
                    export MAKEFLAGS="${MAKEFLAGS:+${MAKEFLAGS} }--jobserver-auth=fifo:${fifo_path}"
                    use_jobserver=1
                fi
                ;;
        esac
    fi
    if [ "${use_jobserver}" -eq 1 ]; then
        echo "==> Building xr_3da, xrUnpack, shader_corpus_parity_test, and sdl_gpu_offscreen_test (jobserver: ${MAKEFLAGS})"
    else
        if [ "${JOBS}" = "auto" ]; then
            JOBS="$(nproc 2>/dev/null || echo 4)"
        fi
        build_parallel_args=(--parallel "${JOBS}")
        echo "==> Building xr_3da, xrUnpack, shader_corpus_parity_test, and sdl_gpu_offscreen_test (-j${JOBS})"
    fi
    cmake --build "${BUILD_DIR}" "${build_parallel_args[@]}" --target xr_3da xrUnpack shader_corpus_parity_test sdl_gpu_offscreen_test

    echo "==> Verifying dsgraph Strict Weak Ordering under packaging libstdc++ (sdl_gpu_offscreen_test --dsgraph-sort-only)"
    test_ld_path="${SRC_DIR}"
    if [ -n "${OPENXRAY_LINUX_DEPS_PREFIX:-}" ] && [ -d "${OPENXRAY_LINUX_DEPS_PREFIX}/lib" ]; then
        test_ld_path="${test_ld_path}:${OPENXRAY_LINUX_DEPS_PREFIX}/lib"
    fi
    if [ -n "${LD_LIBRARY_PATH:-}" ]; then
        test_ld_path="${test_ld_path}:${LD_LIBRARY_PATH}"
    fi
    LD_LIBRARY_PATH="${test_ld_path}" "${BUILD_DIR}/tests/render/sdl_gpu_offscreen_test" --dsgraph-sort-only
fi

for req_bin in xr_3da xrUnpack; do
    if [ ! -f "${SRC_DIR}/${req_bin}" ]; then
        echo "ERROR: ${SRC_DIR}/${req_bin} not found." >&2
        exit 1
    fi
done

echo "==> Cleaning staging directories in ${DIST_DIR}"
rm -rf "${PKG_DIR}" "${DBG_DIR}" "${TARBALL_PATH}" "${DBGSYM_PATH}"
mkdir -p "${PKG_DIR}" "${LIB_DIR}" "${DBG_DIR}"

cp "${SRC_DIR}/xr_3da" "${PKG_DIR}/xr_3da"
cp "${SRC_DIR}/xrUnpack" "${PKG_DIR}/xrUnpack"
chmod +w "${PKG_DIR}/xr_3da" "${PKG_DIR}/xrUnpack"

echo "==> Verifying direct dynamic dependencies on xr_3da"
needed_libs="$(readelf -d "${PKG_DIR}/xr_3da" | awk '/\(NEEDED\)/ { if (match($0, /\[[^\]]+\]/)) print substr($0, RSTART+1, RLENGTH-2) }')"
if ! printf '%s\n' "${needed_libs}" | grep -qxF "libopenal.so.1"; then
    echo "ERROR: xr_3da DT_NEEDED does not directly list libopenal.so.1." >&2
    exit 1
fi
if ! printf '%s\n' "${needed_libs}" | grep -qxF "libSDL3.so.0"; then
    echo "ERROR: xr_3da DT_NEEDED does not directly list libSDL3.so.0 (was SDL3 linked statically?)." >&2
    exit 1
fi

is_excluded_lib() {
    case "$1" in
        linux-vdso.so.*|ld-linux-x86-64.so.*|ld-linux*.so.*|\
        libc.so.*|libm.so.*|libpthread.so.*|libdl.so.*|librt.so.*|libresolv.so.*|\
        libstdc++.so.*|libgcc_s.so.*|libmvec.so.*|\
        libvulkan.so.*|libGL*.so.*|libEGL*.so.*|libdrm*.so.*|\
        libxcb*.so.*|libX11*.so.*|libwayland-*.so.*)
            return 0
            ;;
        *)
            return 1
            ;;
    esac
}

echo "==> Collecting recursive shared library closure into ${LIB_DIR}"
ldd_env_path="${SRC_DIR}:${LIB_DIR}"
if [ -n "${OPENXRAY_LINUX_DEPS_PREFIX:-}" ] && [ -d "${OPENXRAY_LINUX_DEPS_PREFIX}/lib" ]; then
    ldd_env_path="${ldd_env_path}:${OPENXRAY_LINUX_DEPS_PREFIX}/lib"
fi
if [ -n "${LD_LIBRARY_PATH:-}" ]; then
    ldd_env_path="${ldd_env_path}:${LD_LIBRARY_PATH}"
fi

declare -A walked_bins=()
work_remaining=1
while [ "${work_remaining}" = "1" ]; do
    work_remaining=0
    for bin in "${PKG_DIR}/xr_3da" "${PKG_DIR}/xrUnpack" "${LIB_DIR}"/*.so*; do
        [ -f "${bin}" ] || continue
        base_bin="$(basename "${bin}")"
        [ -n "${walked_bins[${base_bin}]:-}" ] && continue
        walked_bins["${base_bin}"]=1

        ldd_out="$(LD_LIBRARY_PATH="${ldd_env_path}" ldd "${bin}")" || {
            echo "ERROR: ldd failed on ${bin}" >&2
            exit 1
        }
        while IFS= read -r line; do
            line="${line#"${line%%[![:space:]]*}"}"
            [ -n "${line}" ] || continue
            case "${line}" in
                *"=> not found"*)
                    echo "ERROR: unresolved shared library dependency in ${base_bin}: ${line}" >&2
                    exit 1
                    ;;
                *" => "*)
                    dep_name="${line%% => *}"
                    rest="${line#* => }"
                    dep_path="${rest% (0x*}"
                    dep_base="$(basename "${dep_name}")"
                    if is_excluded_lib "${dep_base}"; then
                        continue
                    fi
                    if [ ! -f "${dep_path}" ]; then
                        echo "ERROR: resolved library path does not exist for ${dep_name}: ${dep_path}" >&2
                        exit 1
                    fi
                    if [ ! -f "${LIB_DIR}/${dep_base}" ]; then
                        cp -L "${dep_path}" "${LIB_DIR}/${dep_base}"
                        chmod +w "${LIB_DIR}/${dep_base}"
                        work_remaining=1
                    fi
                    ;;
            esac
        done <<< "${ldd_out}"
    done
done

for sofile in "${LIB_DIR}"/*.so*; do
    [ -f "${sofile}" ] || continue
    sobase="$(basename "${sofile}")"
    if is_excluded_lib "${sobase}"; then
        echo "ERROR: excluded graphics/display/OS-base library bundled in lib/: ${sobase}" >&2
        exit 1
    fi
done

echo "==> Rewriting DT_RUNPATH via patchelf"
patchelf --set-rpath '$ORIGIN:$ORIGIN/lib' "${PKG_DIR}/xr_3da"
patchelf --set-rpath '$ORIGIN:$ORIGIN/lib' "${PKG_DIR}/xrUnpack"
for sofile in "${LIB_DIR}"/*.so*; do
    [ -f "${sofile}" ] || continue
    patchelf --set-rpath '$ORIGIN' "${sofile}"
done

verify_elf_runpath() {
    local elf="$1"
    local expected="$2"
    local dyn runpath
    dyn="$(readelf -d "${elf}")"
    if printf '%s\n' "${dyn}" | grep -q '(RPATH)'; then
        echo "ERROR: legacy DT_RPATH found in ${elf}; expected DT_RUNPATH." >&2
        exit 1
    fi
    runpath="$(printf '%s\n' "${dyn}" | awk '/\(RUNPATH\)/ { if (match($0, /\[[^\]]+\]/)) print substr($0, RSTART+1, RLENGTH-2) }')"
    if [ "${runpath}" != "${expected}" ]; then
        echo "ERROR: unexpected DT_RUNPATH in ${elf}: got '${runpath}', expected '${expected}'." >&2
        exit 1
    fi
    case "${runpath}" in
        */home/*|*/usr/*|*/build/*|/*|*:/*)
            echo "ERROR: absolute path in DT_RUNPATH of ${elf}: '${runpath}'." >&2
            exit 1
            ;;
    esac
}

verify_elf_runpath "${PKG_DIR}/xr_3da" '$ORIGIN:$ORIGIN/lib'
verify_elf_runpath "${PKG_DIR}/xrUnpack" '$ORIGIN:$ORIGIN/lib'
for sofile in "${LIB_DIR}"/*.so*; do
    [ -f "${sofile}" ] || continue
    verify_elf_runpath "${sofile}" '$ORIGIN'
done

if [ "${OPENXRAY_ALLOW_HOST_GLIBC}" != "1" ]; then
    echo "==> Checking ELF ABI ceiling (GLIBC <= ${MAX_GLIBC}, GLIBCXX <= ${MAX_GLIBCXX}; Ubuntu 22.04+ & Steam Runtime Sniper)"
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
    check_elf_abi_ceiling "${PKG_DIR}/xrUnpack"
    for sofile in "${LIB_DIR}"/*.so*; do
        [ -f "${sofile}" ] || continue
        check_elf_abi_ceiling "${sofile}"
    done
fi

echo "==> Splitting debug symbols into ${DBGSYM_PATH}"
split_debug_symbols() {
    local bin="$1"
    local dbg_name
    dbg_name="$(basename "${bin}").debug"
    objcopy --only-keep-debug "${bin}" "${DBG_DIR}/${dbg_name}"
    strip --strip-unneeded "${bin}"
    (cd "${DBG_DIR}" && objcopy --add-gnu-debuglink="${dbg_name}" "${bin}")
}

split_debug_symbols "${PKG_DIR}/xr_3da"
split_debug_symbols "${PKG_DIR}/xrUnpack"
for sofile in "${LIB_DIR}"/*.so*; do
    [ -f "${sofile}" ] || continue
    if readelf -S "${sofile}" | grep -q '\.debug_info'; then
        split_debug_symbols "${sofile}"
    fi
done
tar --zstd -cf "${DBGSYM_PATH}" -C "${DBG_DIR}" .

echo "==> Copying shaders, fonts, configs, scripts, and fsgame.ltx"
mkdir -p "${PKG_DIR}/gamedata/shaders"
cp -R "${REPO_ROOT}/res/gamedata/shaders/gpu" "${PKG_DIR}/gamedata/shaders/gpu"
cp -R "${REPO_ROOT}/res/gamedata/fonts" "${PKG_DIR}/gamedata/fonts"
cp -R "${REPO_ROOT}/res/gamedata/configs" "${PKG_DIR}/gamedata/configs"
cp -R "${REPO_ROOT}/res/gamedata/scripts" "${PKG_DIR}/gamedata/scripts"
find "${PKG_DIR}/gamedata" -name .gitattributes -delete

shader_count="$(find "${PKG_DIR}/gamedata/shaders/gpu" -type f | wc -l)"
if [ "${shader_count}" -ne 290 ]; then
    echo "ERROR: expected 290 files in gamedata/shaders/gpu, found ${shader_count}." >&2
    exit 1
fi
for req_res in \
    "${PKG_DIR}/gamedata/shaders/gpu/variants.ltx" \
    "${PKG_DIR}/gamedata/configs/text/rus/openxray.xml" \
    "${PKG_DIR}/gamedata/scripts/ui_main_menu.script"; do
    if [ ! -f "${req_res}" ]; then
        echo "ERROR: required bundled resource missing: ${req_res}" >&2
        exit 1
    fi
done
if [ -e "${PKG_DIR}/gamedata/levels" ] || [ -e "${PKG_DIR}/resources" ]; then
    echo "ERROR: proprietary game data directories (levels/ or resources/) must not be bundled." >&2
    exit 1
fi

cp "${REPO_ROOT}/res/fsgame.ltx" "${PKG_DIR}/fsgame.ltx"

echo "==> Copying OpenAL Soft HRTF data"
HRTF_DST_DIR="${PKG_DIR}/openal/hrtf"
mkdir -p "${HRTF_DST_DIR}"
HRTF_CANDIDATES=(
    "${OPENAL_HRTF_DIR:-}"
    "${OPENXRAY_LINUX_DEPS_PREFIX:+${OPENXRAY_LINUX_DEPS_PREFIX}/share/openal/hrtf}"
    "/usr/share/openal/hrtf"
    "/usr/local/share/openal/hrtf"
)
for hrtf_src in "${HRTF_CANDIDATES[@]}"; do
    if [ -n "${hrtf_src}" ] && [ -d "${hrtf_src}" ]; then
        cp -R "${hrtf_src}/." "${HRTF_DST_DIR}/"
        break
    fi
done
if ! find "${HRTF_DST_DIR}" -maxdepth 2 -name '*.mhr' | grep -q .; then
    echo "ERROR: no OpenAL .mhr HRTF dataset found (checked OPENAL_HRTF_DIR, /usr/share/openal/hrtf, /usr/local/share/openal/hrtf)." >&2
    exit 1
fi

echo "==> Copying legal notices, LICENSES/, and README.txt"
for legal_file in License.txt NOTICE THIRD_PARTY_NOTICES.md; do
    if [ ! -f "${REPO_ROOT}/${legal_file}" ]; then
        echo "ERROR: ${REPO_ROOT}/${legal_file} not found." >&2
        exit 1
    fi
    cp "${REPO_ROOT}/${legal_file}" "${PKG_DIR}/${legal_file}"
done
if [ ! -d "${REPO_ROOT}/LICENSES" ]; then
    echo "ERROR: ${REPO_ROOT}/LICENSES not found." >&2
    exit 1
fi
cp -R "${REPO_ROOT}/LICENSES" "${PKG_DIR}/LICENSES"
for req_lic in PolyForm-Noncommercial-1.0.0.txt LGPL-2.1-or-later.txt; do
    if [ ! -f "${PKG_DIR}/LICENSES/${req_lic}" ]; then
        echo "ERROR: missing required license text LICENSES/${req_lic}." >&2
        exit 1
    fi
done

cat > "${PKG_DIR}/README.txt" <<'EOF'
OpenXRay for Linux x86_64 & Steam Deck
======================================

This archive contains the OpenXRay engine only (S.T.A.L.K.E.R.: Call of Pripyat
proprietary game assets are NOT included).

Quick Start
-----------
1. Install S.T.A.L.K.E.R.: Call of Pripyat (Steam or standalone).
2. Run `./openxray`. The launcher locates `fsgame.ltx` automatically in this order:
     1) $OPENXRAY_FSGAME_LTX
     2) ./fsgame.ltx (when resources/ or levels/ exist beside ./openxray),
        ../fsgame.ltx (when extracted inside a CoP install), or STALKER-CoP/
     3) ~/Games/STALKER-CoP/fsgame.ltx
     4) ~/.local/share/Steam/steamapps/common/Stalker Call of Pripyat/fsgame.ltx
3. User saves, configs, and logs are stored in:
     ${XDG_DATA_HOME:-~/.local/share}/OpenXRay/_appdata_/

Steam Deck & Troubleshooting
----------------------------
- Set `XR_DECK_1280X800=1` (or SteamOS `SteamDeck=1`) to seed `1280x800` borderless
  window defaults on first launch while preserving native refresh rate.
- Set `OPENXRAY_SAFE_VIDEO=1` to reset `user.ltx` to `1280x800` windowed mode.
- Run `./openxray --dry-run` to inspect resolved paths without launching `xr_3da`.
- Run `./openxray --debug` to capture a `gdb` backtrace.
- Use `./xrUnpack <archive.db?> <out_dir>` to inspect/extract `.db`/`.xdb` archives.
EOF

echo "==> Writing portable openxray launcher"
cat > "${PKG_DIR}/openxray" <<'EOF'
#!/usr/bin/env bash
# OpenXRay portable Linux / Steam Deck launcher.
#
# Discovery precedence for Call of Pripyat fsgame.ltx:
#   1. $OPENXRAY_FSGAME_LTX
#   2. Beside the engine folder (requires resources/ or levels/ for root fsgame.ltx,
#      or STALKER-CoP/fsgame.ltx)
#   3. ~/Games/STALKER-CoP/fsgame.ltx
#   4. ~/.local/share/Steam/steamapps/common/Stalker Call of Pripyat/fsgame.ltx
#      (and ~/.steam/steam/steamapps/common/Stalker Call of Pripyat/fsgame.ltx)

set -u

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PARENT_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"

DRY_RUN="${OPENXRAY_DRY_RUN:-0}"
DEBUG_GDB=0
while [ $# -gt 0 ]; do
    case "$1" in
        --dry-run|--print-config)
            DRY_RUN=1
            shift
            ;;
        --debug)
            DEBUG_GDB=1
            shift
            ;;
        --)
            shift
            break
            ;;
        *)
            break
            ;;
    esac
done

HRTF_BUNDLE_DIR="${SCRIPT_DIR}/openal/hrtf"
if [ -d "${HRTF_BUNDLE_DIR}" ]; then
    export ALSOFT_LOCAL_PATH="${HRTF_BUNDLE_DIR}"
fi

FSGAME_LTX=""
if [ -n "${OPENXRAY_FSGAME_LTX:-}" ]; then
    if [ -f "${OPENXRAY_FSGAME_LTX}" ]; then
        FSGAME_LTX="${OPENXRAY_FSGAME_LTX}"
    else
        echo "ERROR: OPENXRAY_FSGAME_LTX='${OPENXRAY_FSGAME_LTX}' does not exist." >&2
        exit 1
    fi
fi

if [ -z "${FSGAME_LTX}" ]; then
    if [ -f "${SCRIPT_DIR}/fsgame.ltx" ] && { [ -d "${SCRIPT_DIR}/resources" ] || [ -d "${SCRIPT_DIR}/levels" ]; }; then
        FSGAME_LTX="${SCRIPT_DIR}/fsgame.ltx"
    elif [ -f "${PARENT_DIR}/fsgame.ltx" ] && { [ -d "${PARENT_DIR}/resources" ] || [ -d "${PARENT_DIR}/levels" ]; }; then
        FSGAME_LTX="${PARENT_DIR}/fsgame.ltx"
    else
        for cand in \
            "${SCRIPT_DIR}/STALKER-CoP/fsgame.ltx" \
            "${PARENT_DIR}/STALKER-CoP/fsgame.ltx" \
            "${HOME}/Games/STALKER-CoP/fsgame.ltx" \
            "${HOME}/.local/share/Steam/steamapps/common/Stalker Call of Pripyat/fsgame.ltx" \
            "${HOME}/.steam/steam/steamapps/common/Stalker Call of Pripyat/fsgame.ltx"; do
            if [ -f "${cand}" ]; then
                FSGAME_LTX="${cand}"
                break
            fi
        done
    fi
fi

if [ -z "${FSGAME_LTX}" ]; then
    cat >&2 <<ERR
OpenXRay: S.T.A.L.K.E.R.: Call of Pripyat game data (fsgame.ltx) not found.
Searched:
  1. \$OPENXRAY_FSGAME_LTX
  2. ${SCRIPT_DIR}/fsgame.ltx (when resources/ or levels/ exists) or ../fsgame.ltx or STALKER-CoP/fsgame.ltx
  3. ${HOME}/Games/STALKER-CoP/fsgame.ltx
  4. ${HOME}/.local/share/Steam/steamapps/common/Stalker Call of Pripyat/fsgame.ltx
Place game data in one of these locations or set OPENXRAY_FSGAME_LTX=/path/to/fsgame.ltx.
ERR
    exit 1
fi
export OPENXRAY_FSGAME_LTX="${FSGAME_LTX}"

APPDATA_DIR="${XDG_DATA_HOME:-${HOME}/.local/share}/OpenXRay"
mkdir -p "${APPDATA_DIR}/_appdata_/logs"

# -overlaypath uses sscanf("%1023[^ ] ", ...) so route _appdata_ via a space-free symlink.
case "${HOME}" in
    *" "*)
        USER_TAG="$(id -un | tr ' ' '_')"
        OVERLAY_LINK="/tmp/openxray-data-${USER_TAG}"
        ;;
    *)
        OVERLAY_LINK="${HOME}/.openxray-data"
        ;;
esac
if [ ! -L "${OVERLAY_LINK}" ] || [ "$(readlink "${OVERLAY_LINK}")" != "${APPDATA_DIR}" ]; then
    rm -f "${OVERLAY_LINK}"
    ln -s "${APPDATA_DIR}" "${OVERLAY_LINK}"
fi

USER_LTX="${APPDATA_DIR}/_appdata_/user.ltx"
upsert_ltx() {
    local kv="$1"
    local key="${kv%% *}"
    if [ -s "${USER_LTX}" ] && [ "$(tail -c 1 "${USER_LTX}" | wc -l)" -eq 0 ]; then
        printf '\n' >> "${USER_LTX}"
    fi
    if grep -qE "^${key}([[:space:]]|$)" "${USER_LTX}"; then
        sed -i -E -e "s#^${key}([[:space:]].*|\$)#${kv}#" "${USER_LTX}"
    else
        printf '%s\n' "${kv}" >> "${USER_LTX}"
    fi
}

if [ ! -f "${USER_LTX}" ]; then
    : > "${USER_LTX}"
    upsert_ltx "renderer renderer_sdl_gpu"
    if [ "${SteamDeck:-0}" = "1" ] || [ "${XR_DECK_1280X800:-0}" = "1" ]; then
        upsert_ltx "vid_mode 1280x800"
        upsert_ltx "vid_window_mode st_opt_windowed_borderless"
    fi
fi

if [ "${OPENXRAY_SAFE_VIDEO:-0}" = "1" ]; then
    touch "${USER_LTX}"
    upsert_ltx "vid_window_mode st_opt_windowed"
    upsert_ltx "vid_mode 1280x800"
    upsert_ltx "rs_fullscreen off"
fi

if [ "${DRY_RUN}" = "1" ]; then
    printf 'OPENXRAY_FSGAME_LTX=%s\n' "${OPENXRAY_FSGAME_LTX}"
    printf 'APPDATA_DIR=%s\n' "${APPDATA_DIR}"
    printf 'OVERLAY_LINK=%s\n' "${OVERLAY_LINK}"
    printf 'ALSOFT_LOCAL_PATH=%s\n' "${ALSOFT_LOCAL_PATH:-}"
    printf 'USER_LTX=%s\n' "${USER_LTX}"
    printf 'EXEC_BIN=%s\n' "${SCRIPT_DIR}/xr_3da"
    exit 0
fi

if [ "${DEBUG_GDB}" = "1" ]; then
    if ! command -v gdb >/dev/null 2>&1; then
        echo "ERROR: --debug requested but gdb not found on PATH." >&2
        exit 1
    fi
    exec gdb -batch \
        -ex "run" \
        -ex "thread apply all bt" \
        --args "${SCRIPT_DIR}/xr_3da" \
        -overlaypath "${OVERLAY_LINK}/" \
        -nointro "$@"
fi

exec "${SCRIPT_DIR}/xr_3da" \
    -overlaypath "${OVERLAY_LINK}/" \
    -nointro "$@"
EOF
chmod +x "${PKG_DIR}/openxray"

echo "==> Creating portable tarball ${TARBALL_PATH}"
tar -czf "${TARBALL_PATH}" -C "${DIST_DIR}" "${PKG_STEM}"

echo "==> Self-verifying extracted portable archive"
VERIFY_DIR="$(mktemp -d)"
cleanup_verify() {
    rm -rf "${VERIFY_DIR}"
}
trap cleanup_verify EXIT

tar -xzf "${TARBALL_PATH}" -C "${VERIFY_DIR}"
VERIFY_PKG="${VERIFY_DIR}/${PKG_STEM}"

verify_elf_runpath "${VERIFY_PKG}/xr_3da" '$ORIGIN:$ORIGIN/lib'
verify_elf_runpath "${VERIFY_PKG}/xrUnpack" '$ORIGIN:$ORIGIN/lib'

for check_bin in "${VERIFY_PKG}/xr_3da" "${VERIFY_PKG}/xrUnpack"; do
    ldd_check="$(LD_LIBRARY_PATH="" ldd "${check_bin}")"
    if printf '%s\n' "${ldd_check}" | grep -q '=> not found'; then
        echo "ERROR: extracted $(basename "${check_bin}") has unresolved dependencies:" >&2
        printf '%s\n' "${ldd_check}" >&2
        exit 1
    fi
done

ldd_xr3da="$(LD_LIBRARY_PATH="" ldd "${VERIFY_PKG}/xr_3da")"
if ! printf '%s\n' "${ldd_xr3da}" | grep -q "libopenal.so.1 => ${VERIFY_PKG}/lib/libopenal.so.1"; then
    echo "ERROR: extracted xr_3da did not resolve libopenal.so.1 from ${VERIFY_PKG}/lib." >&2
    printf '%s\n' "${ldd_xr3da}" >&2
    exit 1
fi
if ! printf '%s\n' "${ldd_xr3da}" | grep -q "libSDL3.so.0 => ${VERIFY_PKG}/lib/libSDL3.so.0"; then
    echo "ERROR: extracted xr_3da did not resolve libSDL3.so.0 from ${VERIFY_PKG}/lib." >&2
    printf '%s\n' "${ldd_xr3da}" >&2
    exit 1
fi

set +e
unpack_out="$("${VERIFY_PKG}/xrUnpack" 2>&1)"
unpack_rc=$?
set -e
if [ "${unpack_rc}" -ne 1 ] || ! printf '%s\n' "${unpack_out}" | grep -q "Usage:"; then
    echo "ERROR: extracted xrUnpack smoke failed (rc=${unpack_rc}): ${unpack_out}" >&2
    exit 1
fi

VERIFY_HOME="${VERIFY_DIR}/home"
mkdir -p "${VERIFY_HOME}"
dry_out="$(HOME="${VERIFY_HOME}" OPENXRAY_FSGAME_LTX="${VERIFY_PKG}/fsgame.ltx" "${VERIFY_PKG}/openxray" --dry-run)"
if ! printf '%s\n' "${dry_out}" | grep -q "^OPENXRAY_FSGAME_LTX=${VERIFY_PKG}/fsgame.ltx$"; then
    echo "ERROR: extracted openxray --dry-run failed: ${dry_out}" >&2
    exit 1
fi

SMOKE_DIR="${VERIFY_DIR}/smoke_game"
mkdir -p \
    "${SMOKE_DIR}/gamedata/configs" \
    "${SMOKE_DIR}/gamedata/shaders" \
    "${SMOKE_DIR}/_appdata_/logs" \
    "${SMOKE_DIR}/_appdata_/savedgames" \
    "${SMOKE_DIR}/_appdata_/screenshots"

cat > "${SMOKE_DIR}/fsgame.ltx" <<'EOF'
$app_data_root$ = true| false| $fs_root$| _appdata_\
$arch_dir$ = false| false| $fs_root$
$game_data$ = false| true| $fs_root$| gamedata\
$game_config$ = true| false| $game_data$| configs\
$game_shaders$ = true| true| $game_data$| shaders\
$logs$ = true| false| $app_data_root$| logs\
$screenshots$ = true| false| $app_data_root$| screenshots\
$game_saves$ = true| false| $app_data_root$| savedgames\
$downloads$ = false| false| $app_data_root$
EOF

printf '[sound]\nocclusion_scale = 0.5\n' > "${SMOKE_DIR}/gamedata/configs/system.ltx"
printf '[game_type]\n' > "${SMOKE_DIR}/gamedata/configs/game.ltx"

SDL_VIDEODRIVER=offscreen \
SDL_AUDIODRIVER=dummy \
"${VERIFY_PKG}/xr_3da" -platform null -nogame -nosound -max_frames 1 -fsltx "${SMOKE_DIR}/fsgame.ltx"

SDL_VIDEODRIVER=offscreen \
SDL_AUDIODRIVER=dummy \
OPENXRAY_FSGAME_LTX="${SMOKE_DIR}/fsgame.ltx" \
HOME="${VERIFY_HOME}" \
"${VERIFY_PKG}/openxray" -platform null -nogame -nosound -max_frames 1

run_zaton_qa=0
case "${OPENXRAY_VERIFY_ZATON_QA}" in
    1|true|yes)
        run_zaton_qa=1
        ;;
    auto)
        if [ -d "${OPENXRAY_GAME_DIR}/resources" ] || [ -d "${OPENXRAY_GAME_DIR}/levels" ]; then
            run_zaton_qa=1
        else
            echo "==> Skipping Zaton QA (OPENXRAY_VERIFY_ZATON_QA=auto and CoP assets absent at ${OPENXRAY_GAME_DIR})"
        fi
        ;;
    0|false|no|"")
        ;;
    *)
        echo "ERROR: invalid OPENXRAY_VERIFY_ZATON_QA='${OPENXRAY_VERIFY_ZATON_QA}' (expected 0, 1, or auto)." >&2
        exit 2
        ;;
esac

if [ "${run_zaton_qa}" -eq 1 ]; then
    echo "==> Running post-packaging Zaton save_load_cycle gate"
    zaton_qa_args=(
        --tarball "${TARBALL_PATH}"
        --game-dir "${OPENXRAY_GAME_DIR}"
        --timeout "${OPENXRAY_QA_TIMEOUT}"
    )
    if [ -n "${OPENXRAY_QA_DOCKER_IMAGE}" ]; then
        zaton_qa_args+=(--docker-image "${OPENXRAY_QA_DOCKER_IMAGE}")
    fi
    if [ -x "${BUILD_DIR}/tests/render/sdl_gpu_offscreen_test" ]; then
        zaton_qa_args+=(--dsgraph-test "${BUILD_DIR}/tests/render/sdl_gpu_offscreen_test")
    fi
    if [ "${OPENXRAY_ALLOW_HOST_GLIBC}" = "1" ]; then
        zaton_qa_args+=(--allow-host-glibc)
    fi
    bash "${REPO_ROOT}/scripts/linux/verify_packaged_zaton_qa.sh" "${zaton_qa_args[@]}"
fi

echo
echo "==> Done"
echo "  Tarball      : ${TARBALL_PATH}"
echo "  Debug symbols: ${DBGSYM_PATH}"
