# macOS helper scripts

## Installing S.T.A.L.K.E.R.: Call of Pripyat via steamcmd

OpenXRay is just the engine. To run it, you need game data (`resources/` /
`levels/` / `localization/` and `fsgame.ltx`) from an owned copy of the game.
There is no native Steam build of CoP/CS on macOS, so we install the Windows
depot through `steamcmd`.

### Prereqs

- A Steam account that owns the title:
  - Call of Pripyat — appid `41700`
  - Clear Sky — appid `20510`
- `steamcmd` installed: `brew install --cask steamcmd`.

### Install

Preferred — via the top-level Makefile:

```bash
make install-game STEAM_LOGIN=yourname
```

Override target / install dir:

```bash
make install-game STEAM_LOGIN=yourname APPID=20510 GAME_DIR=$HOME/Games/STALKER-CS
```

Or call the script directly (same env-var interface):

```bash
STEAM_LOGIN=yourname scripts/mac/install-cop-steamcmd.sh
STEAM_LOGIN=yourname INSTALL_DIR=$HOME/Games/STALKER-CS APPID=20510 \
  scripts/mac/install-cop-steamcmd.sh
```

On first login Steam Guard sends a code by email; `steamcmd` will prompt
for it. Credentials are cached, later runs are non-interactive.

### After install

If you used the default `GAME_DIR` (`$HOME/Games/STALKER-CoP`), link `res/gamedata`
and run:

```bash
make link-gamedata
make run
```

If you installed elsewhere, pass `FSGAME_LTX` explicitly:

```bash
make run FSGAME_LTX="$HOME/Games/STALKER-CS/fsgame.ltx"
```

## Packaging `.app` and `.dmg`

Release bundles must start on macOS 14 (`LSMinimumSystemVersion`). Homebrew dylibs from a newer
host carry a newer `minos`, so the engine is linked against an isolated prefix instead:

```bash
scripts/mac/bootstrap_macos14_deps.sh          # ~1 min once; no-op when up to date (--force rebuilds)
cmake --preset macos-arm64-release \
  -DCMAKE_IGNORE_PREFIX_PATH="/opt/homebrew;/opt/homebrew/opt/openal-soft;/opt/homebrew/opt/jpeg-turbo;/usr/local"
```

The script builds pinned, SHA-256-verified sources (libogg, libvorbis, libtheora, libjpeg-turbo,
OpenAL Soft, mimalloc, SDL3) with `MACOSX_DEPLOYMENT_TARGET=14.0` into
`~/.cache/openxray-deps-macos14` (override: `OPENXRAY_MACOS_DEPS_PREFIX`). It does not touch
`/opt/homebrew` or `/usr/local` and needs no `sudo`. `CMakePresets.json` prefers this prefix.

- `make package` (or `scripts/mac/package_app.sh`): builds `macos-arm64-release`
  and packages `dist/OpenXRay.app` with the bundled dylibs, SDL_GPU shaders
  (`Contents/Resources/gamedata/shaders/gpu`), OpenAL Soft HRTF data, and
  ad-hoc codesigning (`codesign --verify --deep --strict`). Packaging fails when any bundled
  Mach-O has `minos` above `OPENXRAY_MAX_MINOS` (default `14.0`), an absolute `LC_RPATH`, or a
  dependency outside `/System`, `/usr/lib` and `@rpath`. `OPENXRAY_ALLOW_HOST_MINOS=1` skips only
  the `minos` check for local-only bundles.
- `make all-in-one` (or `scripts/mac/package_all_in_one.sh`): creates
  `dist/OpenXRay-AllInOne.dmg` containing `OpenXRay.app` and `STALKER-CoP/`
  side-by-side.

## Sampling a hung process

```bash
make sample-hang
# or: SAMPLE_PID=<pid> scripts/mac/sample-hang.sh
```

Saves a multi-thread `sample` trace to `~/Downloads/sample-TIMESTAMP.txt`.

## Notes

- `+@sSteamCmdForcePlatformType windows` is mandatory and must come before
  `+login` — otherwise Steam refuses to serve a non-existent macOS depot.
- Call of Chernobyl is a mod, not a Steam title. Install on top of a
  working CoP separately.
- `install-cop-steamcmd.sh` is idempotent (`app_update ... validate`) —
  re-running it resumes or repairs a broken install.
