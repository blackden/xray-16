#!/usr/bin/env bash
# Build an "all-in-one" DMG: OpenXRay.app + STALKER-CoP/ game data side-by-side.
# Receiver mounts the DMG and drags both into /Applications/ — no steamcmd, no
# CLI work, just double-click.
#
# Inputs (env, with defaults matching CMakePresets.json):
#   GAMEDATA_SRC   Directory containing fsgame.ltx + game data (default:
#                  $HOME/Games/STALKER-CoP)
#   HOST_ARCH      arm64 | x86_64 (default: $(uname -m))
#   BUILD_TYPE     CMake config of the built engine (default: Release)
#   APP_VERSION    Version string passed through to package_app.sh (default: dev)
#
# Output: dist/OpenXRay-AllInOne.dmg

set -euo pipefail

GAMEDATA_SRC="${GAMEDATA_SRC:-${HOME}/Games/STALKER-CoP}"
HOST_ARCH="${HOST_ARCH:-$(uname -m)}"
BUILD_TYPE="${BUILD_TYPE:-Release}"
APP_VERSION="${APP_VERSION:-dev}"

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
DIST_DIR="${REPO_ROOT}/dist"
STAGE_DIR="${DIST_DIR}/all-in-one"
DMG_PATH="${DIST_DIR}/OpenXRay-AllInOne.dmg"
VOL_NAME="OpenXRay-AllInOne"

# --- 1. Validate the game data source --------------------------------------

if [ ! -f "${GAMEDATA_SRC}/fsgame.ltx" ]; then
    echo "ERROR: ${GAMEDATA_SRC}/fsgame.ltx not found." >&2
    echo "       Pass GAMEDATA_SRC=/path/to/STALKER-CoP," >&2
    echo "       or run 'make install-game STEAM_LOGIN=...' first." >&2
    exit 1
fi
for required in levels resources localization; do
    if [ ! -d "${GAMEDATA_SRC}/${required}" ]; then
        echo "ERROR: ${GAMEDATA_SRC}/${required}/ is missing — incomplete game install?" >&2
        exit 1
    fi
done

# --- 2. Build the .app bundle into the staging dir --------------------------

echo "==> Cleaning ${STAGE_DIR}"
rm -rf "${STAGE_DIR}"
mkdir -p "${STAGE_DIR}"

echo "==> Building OpenXRay.app via scripts/mac/package_app.sh"
BUILD_TYPE="${BUILD_TYPE}" \
HOST_ARCH="${HOST_ARCH}" \
APP_VERSION="${APP_VERSION}" \
DEFAULT_FSGAME_LTX="/Applications/STALKER-CoP/fsgame.ltx" \
    "${REPO_ROOT}/scripts/mac/package_app.sh"

if [ ! -d "${DIST_DIR}/OpenXRay.app" ]; then
    echo "ERROR: ${DIST_DIR}/OpenXRay.app not produced by package_app.sh" >&2
    exit 1
fi
echo "==> Moving OpenXRay.app into staging dir"
mv "${DIST_DIR}/OpenXRay.app" "${STAGE_DIR}/OpenXRay.app"

# --- 3. Copy game data subset -----------------------------------------------

GAME_OUT="${STAGE_DIR}/STALKER-CoP"
mkdir -p "${GAME_OUT}"

echo "==> Copying root files (fsgame.ltx, user.ltx)"
cp "${GAMEDATA_SRC}/fsgame.ltx" "${GAME_OUT}/fsgame.ltx"
if [ -f "${GAMEDATA_SRC}/user.ltx" ]; then
    cp "${GAMEDATA_SRC}/user.ltx" "${GAME_OUT}/user.ltx"
fi

copy_dir() {
    local name="$1"
    local src="${GAMEDATA_SRC}/${name}"
    if [ ! -e "${src}" ]; then
        echo "  (skip: ${name}/ not present)"
        return
    fi
    local size
    size=$(du -sh "${src}" 2>/dev/null | awk '{print $1}')
    echo "  ${name}/  (${size})"
    rsync -aL --exclude '_appdata_' "${src}/" "${GAME_OUT}/${name}/"
}

echo "==> Copying game data subset to ${GAME_OUT}"
for d in gamedata levels localization mp patches resources; do
    copy_dir "$d"
done

# Remove previously seeded OpenXRay-owned bundle assets (retired GL shaders,
# SDL_GPU shaders, fonts, localization openxray.xml, bundled scripts) so stale copies
# inside STALKER-CoP/gamedata/ never shadow updated
# OpenXRay.app/Contents/Resources/gamedata/ overlays on upgrade.
echo "==> Cleaning stale OpenXRay bundle copies from ${GAME_OUT}/gamedata"
rm -rf "${GAME_OUT}/gamedata/shaders/gl" \
       "${GAME_OUT}/gamedata/shaders/gpu" \
       "${GAME_OUT}/gamedata/fonts"
rmdir "${GAME_OUT}/gamedata/shaders" 2>/dev/null || true
for stale_xml in "${GAME_OUT}/gamedata/configs/text/"*/openxray.xml; do
    if [ -e "${stale_xml}" ]; then
        rm -f "${stale_xml}"
    fi
done
if [ -d "${REPO_ROOT}/res/gamedata/scripts" ] && [ -d "${GAME_OUT}/gamedata/scripts" ]; then
    for s in "${REPO_ROOT}/res/gamedata/scripts/"*.script; do
        [ -f "${s}" ] || continue
        base="$(basename "${s}")"
        rm -f "${GAME_OUT}/gamedata/scripts/${base}"
    done
    rmdir "${GAME_OUT}/gamedata/scripts" 2>/dev/null || true
fi
rmdir "${GAME_OUT}/gamedata" 2>/dev/null || true

if [ -e "${GAME_OUT}/_appdata_" ]; then
    echo "==> Removing stray ${GAME_OUT}/_appdata_ (saves go to ~/Library/Application Support/OpenXRay/)"
    rm -rf "${GAME_OUT}/_appdata_"
fi

# --- 4. Legal notices & README.txt for the receiver -------------------------

echo "==> Copying legal notices and license texts into staging dir"
echo "    NOTE: Bundled STALKER-CoP/ assets are strictly for private local use"
echo "          by a legal owner and must NOT be publicly redistributed."
for legal_file in License.txt NOTICE THIRD_PARTY_NOTICES.md; do
    if [ ! -f "${REPO_ROOT}/${legal_file}" ]; then
        echo "ERROR: ${REPO_ROOT}/${legal_file} not found." >&2
        exit 1
    fi
    cp "${REPO_ROOT}/${legal_file}" "${STAGE_DIR}/${legal_file}"
done
if [ ! -d "${REPO_ROOT}/LICENSES" ]; then
    echo "ERROR: ${REPO_ROOT}/LICENSES not found." >&2
    exit 1
fi
cp -R "${REPO_ROOT}/LICENSES" "${STAGE_DIR}/LICENSES"

echo "==> Writing README.txt"
cat > "${STAGE_DIR}/README.txt" <<'EOF'
OpenXRay All-in-One for macOS
=============================

Contents:
  - OpenXRay.app    -- OpenXRay engine (S.T.A.L.K.E.R.: Call of Pripyat)
  - STALKER-CoP/    -- Game data and OpenXRay gamedata overlay

Installation (one-time):
  1. Drag BOTH items into /Applications/:
       - OpenXRay.app
       - STALKER-CoP
  2. Open /Applications/OpenXRay.app
       - On first launch of an unsigned/ad-hoc build downloaded from the web,
         right-click -> Open -> Open (or allow it in System Settings ->
         Privacy & Security).

Notes:
  - To force windowed mode on launch if needed for troubleshooting, run:
      OPENXRAY_SAFE_VIDEO=1 open /Applications/OpenXRay.app
  - To pass a custom fsgame.ltx path (spaces supported), set:
      OPENXRAY_FSGAME_LTX="/path/to/fsgame.ltx" open /Applications/OpenXRay.app

Storage locations:
  - Game data       : /Applications/STALKER-CoP/
  - Saves & config  : ~/Library/Application Support/OpenXRay/
  - Launcher log    : ~/Library/Logs/OpenXRay/openxray.log
  - Engine logs     : ~/Library/Application Support/OpenXRay/logs/

Requirements:
  - macOS 14.0 (Sonoma) or newer
  - Apple Silicon (arm64)

Legal Notice (PRIVATE LOCAL USE ONLY):
  - STALKER-CoP/ contains copyrighted game assets from S.T.A.L.K.E.R.: Call of
    Pripyat. This all-in-one DMG is strictly for private local use by a legal
    owner of the game and MUST NOT be uploaded or publicly redistributed.
  - See License.txt, NOTICE, THIRD_PARTY_NOTICES.md, and LICENSES/ for engine
    and third-party license terms.
EOF

# --- 5. Build the DMG -------------------------------------------------------

echo "==> Building DMG at ${DMG_PATH}"
rm -f "${DMG_PATH}"
hdiutil create \
    -volname "${VOL_NAME}" \
    -srcfolder "${STAGE_DIR}" \
    -ov \
    -format UDZO \
    "${DMG_PATH}" >/dev/null

DMG_SIZE=$(du -h "${DMG_PATH}" | awk '{print $1}')
STAGE_SIZE=$(du -sh "${STAGE_DIR}" | awk '{print $1}')

echo
echo "==> Done"
echo "  Staging dir : ${STAGE_DIR}  (${STAGE_SIZE} on disk)"
echo "  DMG         : ${DMG_PATH}  (${DMG_SIZE})"
echo
echo "Smoke test:"
echo "  hdiutil attach '${DMG_PATH}'"
echo "  open '/Volumes/${VOL_NAME}/OpenXRay.app'"
echo "  hdiutil detach '/Volumes/${VOL_NAME}'"
