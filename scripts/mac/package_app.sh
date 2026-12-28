#!/usr/bin/env bash
# Package a built xr_3da + Homebrew dylibs into a standalone macOS .app bundle.
#
# Reads inputs from environment (defaults match CMakePresets.json):
#   BUILD_TYPE          CMake config used for the build (default: Release)
#   HOST_ARCH           arm64 or x86_64 (default: $(uname -m))
#   APP_VERSION         version string in Info.plist (default: dev)
#   BUNDLE_ID           reverse-DNS bundle identifier (default: com.blackden.openxray)
#   PRODUCT_NAME        user-visible app name and bundle stem (default: OpenXRay)
#   DEFAULT_FSGAME_LTX  fallback game data path baked into the launcher
#
# Output: dist/${PRODUCT_NAME}.app
#
# Engine modules are statically linked into xr_3da (BUILD_SHARED_LIBS=OFF).
# Third-party Homebrew dylib references (/opt/homebrew/, /usr/local/{opt,Cellar,lib}/,
# @loader_path/, @rpath/) are walked recursively, bundled into Contents/MacOS/,
# and rewritten to @rpath/<basename>. Shaders from res/gamedata/shaders/gpu,
# res/fsgame.ltx, and OpenAL Soft HRTF data are bundled into Contents/Resources/,
# and the bundle is ad-hoc codesigned and verified with codesign --verify --deep --strict.

set -euo pipefail

BUILD_TYPE="${BUILD_TYPE:-Release}"
HOST_ARCH="${HOST_ARCH:-$(uname -m)}"
APP_VERSION="${APP_VERSION:-dev}"
BUNDLE_ID="${BUNDLE_ID:-com.blackden.openxray}"
PRODUCT_NAME="${PRODUCT_NAME:-OpenXRay}"
DEFAULT_FSGAME_LTX="${DEFAULT_FSGAME_LTX:-\$HOME/Games/STALKER-CoP/fsgame.ltx}"
# Isolated macOS 14.0 dependency prefix (scripts/mac/bootstrap_macos14_deps.sh) and the highest
# LC_BUILD_VERSION minos any bundled Mach-O may carry (LSMinimumSystemVersion is 14.0).
DEPS_PREFIX="${OPENXRAY_MACOS_DEPS_PREFIX:-${HOME}/.cache/openxray-deps-macos14}"
MAX_MINOS="${OPENXRAY_MAX_MINOS:-14.0}"

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
SRC_DIR="${REPO_ROOT}/bin/${HOST_ARCH}/${BUILD_TYPE}"
DIST_DIR="${REPO_ROOT}/dist"
APP_DIR="${DIST_DIR}/${PRODUCT_NAME}.app"
MACOS_DIR="${APP_DIR}/Contents/MacOS"
RESOURCES_DIR="${APP_DIR}/Contents/Resources"

if [ ! -f "${SRC_DIR}/xr_3da" ]; then
    echo "ERROR: ${SRC_DIR}/xr_3da not found." >&2
    echo "Build the project first (e.g. cmake --build --preset macos-arm64-release)." >&2
    exit 1
fi

echo "==> Cleaning ${APP_DIR}"
rm -rf "${APP_DIR}"
mkdir -p "${MACOS_DIR}" "${RESOURCES_DIR}"

echo "==> Copying static engine binary from ${SRC_DIR}"
cp "${SRC_DIR}/xr_3da" "${MACOS_DIR}/xr_3da"
chmod +w "${MACOS_DIR}/xr_3da"

# Bundle xrUnpack alongside if built so users can extract vanilla .db archives.
if [ -f "${SRC_DIR}/xrUnpack" ]; then
    cp "${SRC_DIR}/xrUnpack" "${MACOS_DIR}/xrUnpack"
    chmod +w "${MACOS_DIR}/xrUnpack"
fi

echo "==> Walking Homebrew dependency graph"
# Discover every non-system dylib reachable from xr_3da (and xrUnpack if present),
# copy it into Contents/MacOS/, and keep walking until transitively closed.
# Tracking via hidden files (.walked-*, .src-*) avoids bash associative arrays
# because macOS ships bash 3.2.
walk_deps() {
    local binary="$1"
    local own_id=""
    if [[ "$binary" == *.dylib ]]; then
        own_id="$(otool -D "$binary" | awk 'NR==2 {print $1}')"
    fi
    otool -L "$binary" | awk -v own="$own_id" -v pfx="${DEPS_PREFIX}/" '
        NR == 1 { next }
        own != "" && $1 == own { next }
        (pfx != "/" && index($1, pfx) == 1) ||
        $1 ~ /^\/opt\/homebrew\// ||
        $1 ~ /^\/usr\/local\/(opt|Cellar|lib)\// ||
        $1 ~ /^@loader_path\// ||
        $1 ~ /^@rpath\// { print $1 }
    '
}

resolve_dep_path() {
    local dep="$1"
    local binary="$2"
    local base
    base=$(basename "$dep")

    case "$dep" in
        "${DEPS_PREFIX}"/*)
            printf '%s\n' "$dep"
            return 0
            ;;
        /opt/homebrew/*|/usr/local/opt/*|/usr/local/Cellar/*|/usr/local/lib/*)
            printf '%s\n' "$dep"
            return 0
            ;;
        @loader_path/*)
            local rel="${dep#@loader_path/}"
            local src_marker="${MACOS_DIR}/.src-$(basename "$binary")"
            if [ -f "$src_marker" ]; then
                local orig_dir
                orig_dir="$(cat "$src_marker")"
                if [ -f "${orig_dir}/${rel}" ]; then
                    printf '%s\n' "${orig_dir}/${rel}"
                    return 0
                fi
            fi
            if [ -f "${MACOS_DIR}/${base}" ]; then
                printf '%s\n' "${MACOS_DIR}/${base}"
                return 0
            fi
            ;;
        @rpath/*)
            local rel="${dep#@rpath/}"
            if [ -f "${MACOS_DIR}/${base}" ]; then
                printf '%s\n' "${MACOS_DIR}/${base}"
                return 0
            fi
            local src_marker="${MACOS_DIR}/.src-$(basename "$binary")"
            if [ -f "$src_marker" ]; then
                local orig_dir
                orig_dir="$(cat "$src_marker")"
                if [ -f "${orig_dir}/${rel}" ]; then
                    printf '%s\n' "${orig_dir}/${rel}"
                    return 0
                fi
            fi
            local rpath_dir
            while IFS= read -r rpath_dir; do
                [ -n "$rpath_dir" ] || continue
                case "$rpath_dir" in
                    @*) continue ;;
                esac
                if [ -f "${rpath_dir}/${rel}" ]; then
                    printf '%s\n' "${rpath_dir}/${rel}"
                    return 0
                fi
            done < <(otool -l "$binary" | awk '/cmd LC_RPATH/{f=1;next} f && $1=="path"{print $2; f=0}')
            local cand
            for cand in \
                "${DEPS_PREFIX}/lib/${rel}" \
                "/opt/homebrew/lib/${rel}" \
                /opt/homebrew/opt/*/lib/"${rel}" \
                "/usr/local/lib/${rel}" \
                /usr/local/opt/*/lib/"${rel}"; do
                if [ -f "$cand" ]; then
                    printf '%s\n' "$cand"
                    return 0
                fi
            done
            ;;
    esac
    return 1
}

work_remaining=1
while [ "$work_remaining" = "1" ]; do
    work_remaining=0
    for binary in "${MACOS_DIR}/xr_3da" "${MACOS_DIR}/xrUnpack" "${MACOS_DIR}"/*.dylib; do
        [ -f "$binary" ] || continue
        marker="${MACOS_DIR}/.walked-$(basename "$binary")"
        [ -f "$marker" ] && continue
        touch "$marker"
        while IFS= read -r dep; do
            [ -n "$dep" ] || continue
            if ! resolved="$(resolve_dep_path "$dep" "$binary")"; then
                echo "ERROR: cannot resolve dylib dependency '$dep' from $(basename "$binary")" >&2
                exit 1
            fi
            base=$(basename "$resolved")
            if [ ! -f "${MACOS_DIR}/${base}" ]; then
                [ -f "$resolved" ] || { echo "ERROR: $resolved not found" >&2; exit 1; }
                cp -L "$resolved" "${MACOS_DIR}/${base}"
                chmod +w "${MACOS_DIR}/${base}"
                (cd "$(dirname "$resolved")" && pwd) > "${MACOS_DIR}/.src-${base}"
                work_remaining=1
            fi
        done < <(walk_deps "$binary")
    done
done
rm -f "${MACOS_DIR}"/.walked-* "${MACOS_DIR}"/.src-*

echo "==> Rewriting Homebrew paths to @rpath"
add_rpath_if_missing() {
    local binary="$1"
    if ! otool -l "$binary" | grep -F "@executable_path/." >/dev/null; then
        install_name_tool -add_rpath "@executable_path/." "$binary"
    fi
}

fix_homebrew_deps() {
    local binary="$1"
    local dep base
    while IFS= read -r dep; do
        [ -n "$dep" ] || continue
        base=$(basename "$dep")
        if [ "$dep" != "@rpath/${base}" ]; then
            install_name_tool -change "$dep" "@rpath/${base}" "$binary"
        fi
    done < <(walk_deps "$binary")
    if [[ "$binary" == *.dylib ]]; then
        install_name_tool -id "@rpath/$(basename "$binary")" "$binary"
    fi
}

add_rpath_if_missing "${MACOS_DIR}/xr_3da"
if [ -f "${MACOS_DIR}/xrUnpack" ]; then
    add_rpath_if_missing "${MACOS_DIR}/xrUnpack"
fi

for binary in "${MACOS_DIR}"/*; do
    case "$binary" in
        *.dylib|*/xr_3da|*/xrUnpack) fix_homebrew_deps "$binary" ;;
    esac
done

# Absolute LC_RPATH entries (build tree, dependency prefix, Homebrew) must not survive into the bundle.
strip_host_rpaths() {
    local binary="$1" rp
    while IFS= read -r rp; do
        [ -n "$rp" ] || continue
        case "$rp" in
            /*) install_name_tool -delete_rpath "$rp" "$binary" ;;
        esac
    done < <(otool -l "$binary" | awk '/cmd LC_RPATH/{f=1;next} f && $1=="path"{print $2; f=0}')
}
for binary in "${MACOS_DIR}"/*; do
    case "$binary" in
        *.dylib|*/xr_3da|*/xrUnpack) strip_host_rpaths "$binary" ;;
    esac
done

echo "==> Copying SDL_GPU shaders and reference fsgame.ltx"
SHADERS_SRC="${REPO_ROOT}/res/gamedata/shaders/gpu"
if [ ! -d "${SHADERS_SRC}" ]; then
    echo "ERROR: ${SHADERS_SRC} not found." >&2
    exit 1
fi
mkdir -p "${RESOURCES_DIR}/gamedata/shaders"
cp -R "${SHADERS_SRC}" "${RESOURCES_DIR}/gamedata/shaders/gpu"

echo "==> Copying bundled TrueType fonts"
FONTS_SRC="${REPO_ROOT}/res/gamedata/fonts"
if [ ! -d "${FONTS_SRC}" ]; then
    echo "ERROR: ${FONTS_SRC} not found." >&2
    exit 1
fi
mkdir -p "${RESOURCES_DIR}/gamedata"
cp -R "${FONTS_SRC}" "${RESOURCES_DIR}/gamedata/fonts"

echo "==> Copying bundled OpenXRay configs"
CONFIGS_SRC="${REPO_ROOT}/res/gamedata/configs"
if [ ! -d "${CONFIGS_SRC}" ]; then
    echo "ERROR: ${CONFIGS_SRC} not found." >&2
    exit 1
fi
if [ ! -f "${CONFIGS_SRC}/text/rus/openxray.xml" ]; then
    echo "ERROR: ${CONFIGS_SRC}/text/rus/openxray.xml not found." >&2
    exit 1
fi
mkdir -p "${RESOURCES_DIR}/gamedata"
cp -R "${CONFIGS_SRC}" "${RESOURCES_DIR}/gamedata/configs"
rm -f "${RESOURCES_DIR}/gamedata/configs/.gitattributes"

echo "==> Copying bundled OpenXRay scripts"
SCRIPTS_SRC="${REPO_ROOT}/res/gamedata/scripts"
if [ ! -d "${SCRIPTS_SRC}" ]; then
    echo "ERROR: ${SCRIPTS_SRC} not found." >&2
    exit 1
fi
if [ ! -f "${SCRIPTS_SRC}/ui_main_menu.script" ]; then
    echo "ERROR: ${SCRIPTS_SRC}/ui_main_menu.script not found." >&2
    exit 1
fi
mkdir -p "${RESOURCES_DIR}/gamedata"
cp -R "${SCRIPTS_SRC}" "${RESOURCES_DIR}/gamedata/scripts"
rm -f "${RESOURCES_DIR}/gamedata/scripts/.gitattributes"

if [ -f "${REPO_ROOT}/res/fsgame.ltx" ]; then
    cp "${REPO_ROOT}/res/fsgame.ltx" "${RESOURCES_DIR}/fsgame.ltx"
fi

echo "==> Copying legal notices and license texts"
for legal_file in License.txt NOTICE THIRD_PARTY_NOTICES.md; do
    if [ ! -f "${REPO_ROOT}/${legal_file}" ]; then
        echo "ERROR: ${REPO_ROOT}/${legal_file} not found." >&2
        exit 1
    fi
    cp "${REPO_ROOT}/${legal_file}" "${RESOURCES_DIR}/${legal_file}"
done
if [ ! -d "${REPO_ROOT}/LICENSES" ]; then
    echo "ERROR: ${REPO_ROOT}/LICENSES not found." >&2
    exit 1
fi
cp -R "${REPO_ROOT}/LICENSES" "${RESOURCES_DIR}/LICENSES"

echo "==> Copying openal-soft HRTF data"
HRTF_DST_DIR="${RESOURCES_DIR}/openal/hrtf"
mkdir -p "${HRTF_DST_DIR}"
HRTF_CANDIDATES=(
    "${DEPS_PREFIX}/share/openal/hrtf"
    "/opt/homebrew/opt/openal-soft/share/openal/hrtf"
    "/usr/local/opt/openal-soft/share/openal/hrtf"
)
for hrtf_src in "${HRTF_CANDIDATES[@]}"; do
    if [ -d "${hrtf_src}" ]; then
        cp -R "${hrtf_src}/" "${HRTF_DST_DIR}/"
        break
    fi
done

echo "==> Writing Info.plist + PkgInfo"
ICON_FRAGMENT=""
ICON_SRC="${REPO_ROOT}/scripts/mac/openxray.icns"
if [ -f "${ICON_SRC}" ]; then
    cp "${ICON_SRC}" "${RESOURCES_DIR}/openxray.icns"
    ICON_FRAGMENT="    <key>CFBundleIconFile</key>
    <string>openxray</string>
"
fi
cat > "${APP_DIR}/Contents/Info.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleExecutable</key>
    <string>${PRODUCT_NAME}</string>
${ICON_FRAGMENT}    <key>CFBundleIdentifier</key>
    <string>${BUNDLE_ID}</string>
    <key>CFBundleInfoDictionaryVersion</key>
    <string>6.0</string>
    <key>CFBundleName</key>
    <string>${PRODUCT_NAME}</string>
    <key>CFBundlePackageType</key>
    <string>APPL</string>
    <key>CFBundleShortVersionString</key>
    <string>${APP_VERSION}</string>
    <key>CFBundleVersion</key>
    <string>${APP_VERSION}</string>
    <key>LSMinimumSystemVersion</key>
    <string>14.0</string>
    <key>NSPrincipalClass</key>
    <string>NSApplication</string>
    <key>NSHighResolutionCapable</key>
    <true/>
    <key>LSApplicationCategoryType</key>
    <string>public.app-category.games</string>
</dict>
</plist>
EOF
printf "APPLOPXR" > "${APP_DIR}/Contents/PkgInfo"

echo "==> Writing launcher shim"
cat > "${MACOS_DIR}/${PRODUCT_NAME}" <<EOF
#!/bin/bash
# OpenXRay macOS launcher.
#
# Looks for fsgame.ltx in this order:
#   1. \$OPENXRAY_FSGAME_LTX (env override)
#   2. STALKER-CoP/ side-by-side with the .app (DMG / all-in-one layout)
#   3. /Applications/STALKER-CoP/fsgame.ltx
#   4. \$HOME/Applications/STALKER-CoP/fsgame.ltx
#   5. Path baked at build time: ${DEFAULT_FSGAME_LTX}
#
# Exports OPENXRAY_FSGAME_LTX instead of passing -fsltx on the command line so
# paths containing spaces are preserved verbatim. Saves, configs, and engine logs
# go to ~/Library/Application Support/OpenXRay/ via -overlaypath routed through
# a space-free symlink (~/.openxray-data, or /tmp/openxray-data-<user> if \$HOME
# contains spaces).
#
# Pass --debug as the first argument to run under lldb (requires Xcode Command
# Line Tools). Set OPENXRAY_SAFE_VIDEO=1 to force windowed mode in user.ltx.
set -u

export OS_ACTIVITY_MODE=disable
export MallocNanoZone=0

SCRIPT_DIR="\$(cd "\$(dirname "\${BASH_SOURCE[0]}")" && pwd)"

HRTF_BUNDLE_DIR="\${SCRIPT_DIR}/../Resources/openal/hrtf"
if [ -d "\${HRTF_BUNDLE_DIR}" ]; then
    export ALSOFT_LOCAL_PATH="\${HRTF_BUNDLE_DIR}"
fi

LOG_DIR="\${HOME}/Library/Logs/OpenXRay"
mkdir -p "\${LOG_DIR}"

# 1. Cascade-locate fsgame.ltx
FSGAME_LTX=""
for cand in \\
    "\${OPENXRAY_FSGAME_LTX:-}" \\
    "\${SCRIPT_DIR}/../../../STALKER-CoP/fsgame.ltx" \\
    "/Applications/STALKER-CoP/fsgame.ltx" \\
    "\${HOME}/Applications/STALKER-CoP/fsgame.ltx" \\
    "${DEFAULT_FSGAME_LTX}"; do
    if [ -n "\$cand" ] && [ -f "\$cand" ]; then
        FSGAME_LTX="\$cand"
        break
    fi
done
if [ -z "\$FSGAME_LTX" ]; then
    msg="OpenXRay: fsgame.ltx not found. Place STALKER-CoP/ next to OpenXRay.app (e.g. in /Applications/), or set OPENXRAY_FSGAME_LTX."
    echo "\$msg" >> "\${LOG_DIR}/openxray.log"
    osascript -e "display alert \\"OpenXRay\\" message \\"\$msg\\"" >/dev/null 2>&1 || true
    exit 1
fi
export OPENXRAY_FSGAME_LTX="\${FSGAME_LTX}"

# 2. Set up writable _appdata_ location outside the bundle via a space-free
# symlink because -overlaypath is parsed with sscanf("%1023[^ ] ", ...).
APPDATA_DIR="\${HOME}/Library/Application Support/OpenXRay"
mkdir -p "\${APPDATA_DIR}/_appdata_"
case "\${HOME}" in
    *" "*)
        USER_TAG="\$(id -un | tr ' ' '_')"
        OVERLAY_LINK="/tmp/openxray-data-\${USER_TAG}"
        ;;
    *)
        OVERLAY_LINK="\${HOME}/.openxray-data"
        ;;
esac
if [ ! -L "\${OVERLAY_LINK}" ] || [ "\$(readlink "\${OVERLAY_LINK}")" != "\${APPDATA_DIR}" ]; then
    rm -f "\${OVERLAY_LINK}"
    ln -s "\${APPDATA_DIR}" "\${OVERLAY_LINK}"
fi

# Optional escape hatch: force windowed mode in user.ltx only when requested.
if [ "\${OPENXRAY_SAFE_VIDEO:-0}" = "1" ]; then
    USER_LTX="\${APPDATA_DIR}/_appdata_/user.ltx"
    touch "\$USER_LTX"
    upsert_ltx() {
        local kv="\$1"; local key="\${kv%% *}"
        if grep -qE "^\$key " "\$USER_LTX"; then
            sed -i '' -e "s|^\$key .*|\$kv|" "\$USER_LTX"
        else
            printf '%s\\n' "\$kv" >> "\$USER_LTX"
        fi
    }
    upsert_ltx "vid_window_mode st_opt_windowed"
    upsert_ltx "rs_fullscreen off"
fi

# 3. Launch
if [ "\${1:-}" = "--debug" ]; then
    shift
    if ! command -v lldb >/dev/null 2>&1; then
        err="ERROR: --debug requested but lldb not found on PATH. Install Xcode Command Line Tools (xcode-select --install)."
        echo "\$err" | tee -a "\${LOG_DIR}/openxray-debug.log" >&2
        exit 1
    fi
    exec lldb --batch \\
        -o "run" \\
        -k "thread backtrace all" \\
        -k "quit" \\
        -- "\${SCRIPT_DIR}/xr_3da" \\
        -overlaypath "\${OVERLAY_LINK}/" \\
        -nointro "\$@" \\
        >> "\${LOG_DIR}/openxray-debug.log" 2>&1
fi
exec "\${SCRIPT_DIR}/xr_3da" \\
    -overlaypath "\${OVERLAY_LINK}/" \\
    -nointro "\$@" \\
    >> "\${LOG_DIR}/openxray.log" 2>&1
EOF
chmod +x "${MACOS_DIR}/${PRODUCT_NAME}"

echo "==> Verifying hermetic closure and Mach-O minos <= ${MAX_MINOS}"
minos_le() { # got limit
    awk -v got="$1" -v lim="$2" 'BEGIN { split(got,g,"."); split(lim,l,"."); exit ((g[1]+0 < l[1]+0) || (g[1]+0 == l[1]+0 && g[2]+0 <= l[2]+0)) ? 0 : 1 }'
}
for bin in "${MACOS_DIR}/xr_3da" "${MACOS_DIR}/xrUnpack" "${MACOS_DIR}"/*.dylib; do
    [ -f "$bin" ] || continue
    bad_deps="$(otool -L "$bin" | awk 'NR > 1 {print $1}' | grep -Ev '^(/System/|/usr/lib/|@rpath/|@executable_path/|@loader_path/)' || true)"
    if [ -n "${bad_deps}" ]; then
        echo "ERROR: non-hermetic runtime library path(s) in $(basename "$bin"):" >&2
        printf '%s\n' "${bad_deps}" >&2
        exit 1
    fi
    bad_rpaths="$(otool -l "$bin" | awk '/cmd LC_RPATH/{f=1;next} f && $1=="path"{print $2; f=0}' | grep '^/' || true)"
    if [ -n "${bad_rpaths}" ]; then
        echo "ERROR: absolute LC_RPATH in $(basename "$bin"): ${bad_rpaths}" >&2
        exit 1
    fi
    if [ "${OPENXRAY_ALLOW_HOST_MINOS:-0}" != "1" ]; then
        minos="$(vtool -show-build "$bin" | awk '/minos/ {print $2; exit}')"
        if [ -z "${minos}" ] || ! minos_le "${minos}" "${MAX_MINOS}"; then
            echo "ERROR: $(basename "$bin") has minos '${minos}' > ${MAX_MINOS}." >&2
            echo "       Build against the isolated prefix: scripts/mac/bootstrap_macos14_deps.sh" >&2
            echo "       (or set OPENXRAY_ALLOW_HOST_MINOS=1 for a local-only bundle)." >&2
            exit 1
        fi
    fi
done

echo "==> Ad-hoc codesigning bundle"
# Three-pass sign so the outer bundle's CodeResources hashes match the final
# state of every nested binary:
#   1. Deep-sign nested binaries, dylibs, and launcher.
#   2. Sign xr_3da with debug.entitlements (get-task-allow for lldb/sampling).
#   3. Re-seal outer bundle so CodeResources records the updated xr_3da hash.
ENTITLEMENTS="${REPO_ROOT}/scripts/mac/debug.entitlements"
codesign --force --deep --sign - "${APP_DIR}" >/dev/null
codesign --force --sign - --entitlements "${ENTITLEMENTS}" \
    "${MACOS_DIR}/xr_3da" >/dev/null
codesign --force --sign - "${APP_DIR}" >/dev/null

echo "==> Verifying codesign seal"
codesign --verify --deep --strict "${APP_DIR}"

echo
echo "==> Done"
echo "  Bundle: ${APP_DIR}"
echo "  Launch: open '${APP_DIR}'"
echo "  Game data path baked into launcher: ${DEFAULT_FSGAME_LTX}"
echo "  Override at runtime: OPENXRAY_FSGAME_LTX=/path/to/fsgame.ltx open '${APP_DIR}'"
