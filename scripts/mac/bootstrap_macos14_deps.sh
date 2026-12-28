#!/usr/bin/env bash
# Build an isolated macOS 14.0 (arm64) dependency prefix for OpenXRay.
# Does not touch /opt/homebrew or /usr/local. No sudo. Directory removal goes through python shutil.rmtree.
# Usage: scripts/mac/bootstrap_macos14_deps.sh [--force]
set -euo pipefail

# Bump SCHEMA_STAMP whenever a pinned URL, SHA-256 or build flag below changes.
SCHEMA_STAMP="macos14-arm64-v1"
FORCE=0
[ "${1:-}" = "--force" ] && FORCE=1

PREFIX="${OPENXRAY_MACOS_DEPS_PREFIX:-$HOME/.cache/openxray-deps-macos14}"
WORK_DIR="${PREFIX}/_work"
TARBALLS="${PREFIX}/_tarballs"
export PATH="/opt/homebrew/bin:/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin"
export MACOSX_DEPLOYMENT_TARGET="14.0"
JOBS="$(sysctl -n hw.ncpu 2>/dev/null || echo 8)"

rmtree() { python3 -c 'import shutil,sys; [shutil.rmtree(p, ignore_errors=True) for p in sys.argv[1:]]' "$@"; }

# Verify every real dylib: platform MACOS, minos 14.0, hermetic otool -L.
verify_prefix() {
  local f out count=0
  for f in "${PREFIX}"/lib/*.dylib; do
    [ -f "$f" ] && [ ! -L "$f" ] || continue
    count=$((count + 1))
    out="$(vtool -show-build "$f")"
    [ "$(echo "$out" | awk '/platform/ {print $2; exit}')" = "MACOS" ] || { echo "verify: bad platform in $f" >&2; return 1; }
    [ "$(echo "$out" | awk '/minos/ {print $2; exit}')" = "14.0" ] || { echo "verify: minos != 14.0 in $f" >&2; return 1; }
    if otool -L "$f" | awk 'NR>1 {print $1}' | grep -Evq '^(/System/Library/|/usr/lib/|@rpath/)'; then
      echo "verify: non-hermetic dependency in $f" >&2
      return 1
    fi
  done
  [ "${count}" -ge 11 ] || { echo "verify: expected >= 11 dylibs, found ${count}" >&2; return 1; }
  local fam
  for fam in libogg.0 libvorbis.0 libvorbisfile.3 libvorbisenc.2 libtheora.1 libtheoradec.2 libtheoraenc.2 libjpeg.8 libopenal.1 libmimalloc libSDL3.0; do
    ls "${PREFIX}"/lib/"${fam}"*.dylib >/dev/null 2>&1 || { echo "verify: missing ${fam}" >&2; return 1; }
  done
}

if [ "${FORCE}" = "0" ] && grep -q "^schema: ${SCHEMA_STAMP}\$" "${PREFIX}/MANIFEST.txt" 2>/dev/null && verify_prefix 2>/dev/null; then
  echo "==> Up-to-date (${SCHEMA_STAMP}): ${PREFIX}"
  exit 0
fi

mkdir -p "${PREFIX}"
rmtree "${PREFIX}/include" "${PREFIX}/lib" "${PREFIX}/share" "${PREFIX}/bin" "${WORK_DIR}"
mkdir -p "${WORK_DIR}" "${TARBALLS}" "${PREFIX}/lib"

COMMON_CMAKE_ARGS=(
  -G Ninja
  -DCMAKE_BUILD_TYPE=Release
  -DCMAKE_INSTALL_PREFIX="${PREFIX}"
  -DCMAKE_PREFIX_PATH="${PREFIX}"
  -DCMAKE_IGNORE_PREFIX_PATH="/opt/homebrew;/usr/local"
  -DCMAKE_OSX_ARCHITECTURES=arm64
  -DCMAKE_OSX_DEPLOYMENT_TARGET=14.0
  -DCMAKE_POLICY_VERSION_MINIMUM=3.5
  -DCMAKE_INSTALL_NAME_DIR="@rpath"
  -DCMAKE_MACOSX_RPATH=ON
  -DBUILD_TESTING=OFF
)


fetch() { # name url sha256 -> prints extracted dir
  local name="$1" url="$2" sha="$3"
  local file="${TARBALLS}/$(basename "${url}")"
  echo "==> [${name}] download" >&2
  [ -f "${file}" ] || /usr/bin/curl -fsSL --retry 3 -o "${file}" "${url}"
  local got
  got="$(/usr/bin/shasum -a 256 "${file}" | awk '{print $1}')"
  if [ "${got}" != "${sha}" ]; then
    echo "ERROR: SHA-256 mismatch for ${name}: got ${got}, want ${sha}" >&2
    exit 1
  fi
  local dest="${WORK_DIR}/${name}"
  mkdir -p "${dest}"
  /usr/bin/tar -xf "${file}" -C "${dest}" --strip-components=1
  echo "${name} ${sha} ${url}" >> "${WORK_DIR}/manifest.lines"
  printf '%s\n' "${dest}"
}

cmake_build() { # src name extra-args...
  local src="$1" name="$2"; shift 2
  echo "==> [${name}] cmake configure/build/install" >&2
  cmake -S "${src}" -B "${src}/_build" "${COMMON_CMAKE_ARGS[@]}" "$@" >"${WORK_DIR}/${name}.configure.log" 2>&1 \
    || { tail -40 "${WORK_DIR}/${name}.configure.log" >&2; exit 1; }
  cmake --build "${src}/_build" -j "${JOBS}" >"${WORK_DIR}/${name}.build.log" 2>&1 \
    || { tail -60 "${WORK_DIR}/${name}.build.log" >&2; exit 1; }
  cmake --install "${src}/_build" >"${WORK_DIR}/${name}.install.log" 2>&1 \
    || { tail -40 "${WORK_DIR}/${name}.install.log" >&2; exit 1; }
}

autotools_build() { # src name extra-args...
  local src="$1" name="$2"; shift 2
  echo "==> [${name}] configure/make/install" >&2
  (
    cd "${src}"
    # Upstream configure injects -force_cpusubtype_ALL on darwin, which the arm64 linker rejects.
    /usr/bin/sed -i '' 's/-force_cpusubtype_ALL//g' configure
    CC=/usr/bin/clang \
    CFLAGS="-O3 -arch arm64 -mmacosx-version-min=14.0" \
    LDFLAGS="-arch arm64 -mmacosx-version-min=14.0 -L${PREFIX}/lib" \
    CPPFLAGS="-I${PREFIX}/include" \
    ./configure --prefix="${PREFIX}" --host=aarch64-apple-darwin \
      --enable-shared --disable-static "$@" >"${WORK_DIR}/${name}.configure.log" 2>&1 \
      || { tail -40 "${WORK_DIR}/${name}.configure.log" >&2; exit 1; }
    make -j "${JOBS}" >"${WORK_DIR}/${name}.build.log" 2>&1 \
      || { tail -60 "${WORK_DIR}/${name}.build.log" >&2; exit 1; }
    make install >"${WORK_DIR}/${name}.install.log" 2>&1 \
      || { tail -40 "${WORK_DIR}/${name}.install.log" >&2; exit 1; }
  )
}

SRC="$(fetch libogg-1.3.6 https://ftp.osuosl.org/pub/xiph/releases/ogg/libogg-1.3.6.tar.gz 83e6704730683d004d20e21b8f7f55dcb3383cdf84c0daedf30bde175f774638)"
cmake_build "${SRC}" libogg -DBUILD_SHARED_LIBS=ON -DINSTALL_DOCS=OFF

SRC="$(fetch libvorbis-1.3.7 https://ftp.osuosl.org/pub/xiph/releases/vorbis/libvorbis-1.3.7.tar.xz b33cc4934322bcbf6efcbacf49e3ca01aadbea4114ec9589d1b1e9d20f72954b)"
autotools_build "${SRC}" libvorbis --disable-docs --disable-examples --disable-oggtest --with-ogg="${PREFIX}"

SRC="$(fetch libtheora-1.2.0 https://ftp.osuosl.org/pub/xiph/releases/theora/libtheora-1.2.0.tar.gz 279327339903b544c28a92aeada7d0dcfd0397b59c2f368cc698ac56f515906e)"
autotools_build "${SRC}" libtheora --disable-examples --disable-oggtest --disable-vorbistest --disable-spec --disable-asm --with-ogg="${PREFIX}" --with-vorbis="${PREFIX}"

SRC="$(fetch libjpeg-turbo-3.2.2 https://github.com/libjpeg-turbo/libjpeg-turbo/releases/download/3.2.2/libjpeg-turbo-3.2.2.tar.gz 6d47c2b56790451c118a7a5d6a905c7a0f0ca51ba7adeaf5321f576d95ed385a)"
cmake_build "${SRC}" libjpeg-turbo -DENABLE_SHARED=ON -DENABLE_STATIC=OFF -DWITH_JPEG8=ON -DWITH_TURBOJPEG=OFF

SRC="$(fetch openal-soft-1.25.2 https://openal-soft.org/openal-releases/openal-soft-1.25.2.tar.bz2 1dbaac44e7579d5bc8847ca8db4b2e8b9fd3961041f35ee20def4958301e1089)"
# OpenAL Soft promotes -Wfunction-effects to an error and the macOS 27 SDK CoreAudio callback cast
# trips it; pre-seeding the check_cxx_compiler_flag cache variable disables both flags.
cmake_build "${SRC}" openal-soft \
  -DHAVE_WFUNCTION_EFFECTS=OFF \
  -DLIBTYPE=SHARED -DALSOFT_UTILS=OFF -DALSOFT_NO_CONFIG_UTIL=ON -DALSOFT_EXAMPLES=OFF -DALSOFT_TESTS=OFF \
  -DALSOFT_INSTALL_HRTF_DATA=ON -DALSOFT_BACKEND_COREAUDIO=ON -DALSOFT_BACKEND_WAVE=ON \
  -DALSOFT_BACKEND_SDL2=OFF -DALSOFT_BACKEND_SDL3=OFF -DALSOFT_BACKEND_PORTAUDIO=OFF \
  -DALSOFT_BACKEND_PULSEAUDIO=OFF -DALSOFT_BACKEND_JACK=OFF

SRC="$(fetch mimalloc-3.7.3 https://github.com/microsoft/mimalloc/archive/refs/tags/v3.7.3.tar.gz c588f4c202a6e009258125f163b4964a435aa2c9abc0f158de2a7c8d2682e684)"
cmake_build "${SRC}" mimalloc \
  -DMI_BUILD_SHARED=ON -DMI_BUILD_STATIC=OFF -DMI_BUILD_OBJECT=OFF -DMI_BUILD_TESTS=OFF \
  -DMI_INSTALL_TOPLEVEL=ON -DMI_OSX_INTERPOSE=ON -DMI_OSX_ZONE=ON

SRC="$(fetch SDL3-3.4.22 https://github.com/libsdl-org/SDL/releases/download/release-3.4.22/SDL3-3.4.22.tar.gz 60311d7eb782ba4db8dcf29c01c25e04071973a464a31dd96016dcdbe3ec9427)"
cmake_build "${SRC}" SDL3 -DSDL_SHARED=ON -DSDL_STATIC=OFF -DSDL_TEST_LIBRARY=OFF -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF

echo "==> Normalizing install names to @rpath and re-signing"
find "${PREFIX}/lib" -maxdepth 1 -name '*.la' -delete
for f in "${PREFIX}"/lib/*.dylib; do
  [ -f "$f" ] && [ ! -L "$f" ] || continue
  id_base="$(basename "$(otool -D "$f" | awk 'NR==2 {print $1}')")"
  install_name_tool -id "@rpath/${id_base}" "$f"
  while IFS= read -r dep; do
    [ -n "$dep" ] || continue
    install_name_tool -change "$dep" "@rpath/$(basename "$dep")" "$f"
  done < <(otool -L "$f" | awk -v p="${PREFIX}/lib/" 'NR>1 && index($1,p)==1 {print $1}')
  codesign --force --sign - "$f" >/dev/null 2>&1
done

{
  echo "schema: ${SCHEMA_STAMP}"
  echo "built: $(date -u +%Y-%m-%dT%H:%M:%SZ)"
  echo "MACOSX_DEPLOYMENT_TARGET=14.0 arch=arm64"
  cat "${WORK_DIR}/manifest.lines"
} > "${PREFIX}/MANIFEST.txt"

rmtree "${WORK_DIR}" "${TARBALLS}"
verify_prefix
echo "==> DONE prefix=${PREFIX}"
