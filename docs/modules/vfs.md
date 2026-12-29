# Module: vfs (Layer L0)

## Purpose
Virtual file system: path aliases from `fsgame.ltx` (`CLocatorAPI`, global `FS`),
`.db` archive mounting, OS-backed streams, LTX ini (`CInifile`), XML, editor file
helpers (`EFS_Utils`, `EFS`). Decides where game data lives (`GameDataResolver`)
and saves console config safely (`ConfigSave`). CMake `STATIC` target `xrVfs`
(`src/vfs/`); plugs into `core` through `core::VfsHooks`.

## Allowed Dependencies
- Lower layers: L0 `core` (`PUBLIC xrCore`), L0 `math` (`PUBLIC xrMiscMath`).
- External libraries: none directly (LZO1X decompression via `xrCore` / MIT `xrLzokay`). No SDL since M2.4 (#26): exe and
  pref dirs come from `core/OsPaths.h`.
- Forbidden: SDL, `xrAPI`/`GEnv`, L1–L4 headers (incl. `platform`),
  `Externals/imgui`, `${XRAY_SOURCE_DIR}/src` root includes.

## Public Contract (`include/vfs/`, umbrella `vfs/vfs.h`)
- `vfs.h`: `xray::vfs::RegisterCoreHooks()` — fills `core::VfsHooks`; call once
  before `Core.Initialize`.
- `LocatorAPI.h`: `CLocatorAPI` / `FS` — `_initialize(flags, target, fs_name)`,
  `GetInitTimeMs()`, `r_open`/`w_open`, `exist`, `update_path`, `get_path`,
  `rescan_path`, `MarkRescanNeeded()`, archives.
- `GameDataResolver.hpp`: `GameDataQuery` → `ResolveGameData()` →
  `GameDataPaths {fsgame_ltx, game_root, shader_overlay_dir, appdata_root, source}`.
  Pure: environment comes in via the query (`exists` probe injected).
  `fsgame.ltx` precedence:
  1. `-fsltx <path>` (no probe; a miss is reported by `setup_fs_ltx`);
  2. `$OPENXRAY_FSGAME_LTX`;
  3. `<cwd>/fsgame.ltx`;
  4. `<dir of X.app>/STALKER-CoP/fsgame.ltx` — when `exe_dir`
     (`core::GetExecutableDir`) ends in `X.app/Contents/MacOS` or
     `X.app/Contents/Resources` (reported for bundles, as SDL did; a
     trailing `/` is ignored). Pure string check, also runs on Linux (tests);
  5. `<home>/Games/STALKER-CoP/fsgame.ltx`;
  6. `/Applications/STALKER-CoP/…`, then `<home>/Applications/STALKER-CoP/…`
     (probed on every platform; on Linux these normally do not exist);
  7. `<user pref dir>/fsgame.ltx` (`core::GetUserPrefDir`, same path as
     `SDL_GetPrefPath`) — legacy fallback: `chdir`, symlinks to
     `<datarootdir>/openxray/{fsgame.ltx,gamedata/shaders/gpu}`.
  Shader overlay: first of `X.app/Contents/Resources/gamedata`,
  `<exe_dir>/gamedata`, `<cwd>/res/gamedata`, `<datarootdir>/openxray/gamedata`
  that contains `shaders/gpu` (each dir probed once; with `exe_dir` =
  `Contents/Resources` the first two coincide).
- `ConfigSave.hpp` (#47): `ResolveConfigSavePath(args, default, out)` — trims,
  falls back to the default, forces `.ltx` on the last path component, returns
  false for empty/whitespace/extension-only names (never `.ltx`) and for any
  `..` path component (`..`, `../x`, `a/../b`, `a\..\b`);
  `AtomicWriteFile(path, data, size)` — `<path>.tmp` + fflush + fsync + rename,
  `.tmp` removed on failure (encodes via `ToPosixPath`). Used by `cfg_save`
  (`xrEngine/xr_ioc_cmd.cpp`).
- `PathEncoding.hpp` (#41): locale-independent CP1251 <-> UTF-8 path encoding
  (`RegisterOsRootPrefix`, `ClearOsRootPrefixes`, `Cp1251ToUtf8`, `ToPosixPath`,
  `ToPosixNfdPath`, `Utf8ToCp1251Path`, `FromPosixPath`).
- `xr_ini.h` (`CInifile`), `FileSystem.h` (`EFS_Utils`), `FS_internal.h`
  (`CFileWriter`, `VerifyPath`), `stream_reader.h`, `XML/*`.
- `include/xrCore/*.h`: legacy forwarders to `vfs/*` (transitional).

## Invariants & Ownership
- `$fs_root$` = directory of the resolved `fsgame.ltx` (realpath), or the CWD
  for a bare file name; the resolution source is logged (`* FS: fsgame.ltx source #N`).
- Shader overlay (`mount_shader_overlay`) re-roots `$game_shaders$` only when
  fsgame.ltx keeps it under `$game_data$` and `$game_shaders$/gpu` does not
  exist yet — `-fsltx` golden runs with a symlinked `gamedata/` keep their
  shaders, while legacy `gamedata/shaders/gl/` does not suppress the overlay.
- Config and script overlays (`mount_config_overlay`, `mount_scripts_overlay`,
  via `mount_subdir_overlay`) walk `<shader_overlay_dir>/{configs,scripts}` and
  register missing or archive-backed (`.db`) entries under `$game_config$` /
  `$game_scripts$` with `SetDiskPathOverride` (auto-registering parent folders
  for `file_list` / `file_list_open`). Loose user/mod files (`VFS_STANDARD_FILE`)
  keep precedence, and `rescan_pathes()` re-applies both overlays so runtime
  rescans never drop bundled overrides.
- `-overlaypath <dir>` (`apply_overlay_path`): moves `$logs$` and
  `$app_data_root$`, then rebases every alias whose `m_Root` starts with the old
  `$app_data_root$` path (`$game_saves$`, `$screenshots$`, `$downloads$`, …).
- `FS_Path` keeps CP1251 paths in backslash form internally; every POSIX write/create
  encodes unconditionally via `ToPosixPath` (never heuristic UTF-8/CP1251 guessing
  on filenames), `FS_Path` always inserts a separator between `_Root` and `_Add`
  (#148), `RegisterOsRootPrefix()` preserves non-CP1251 OS roots, and
  `FS_Path::_update`, `CLocatorAPI::file_find_it`, and `CLocatorAPI::file_list`
  (two-pass fallback on empty raw match, #175) fall back to `FromPosixPath`
  for UTF-8 Cyrillic lookups on CP1251-indexed files (#148).
- OS-originated UTF-8 entry points (`setup_fs_ltx`, `setup_fs_path`,
  `mount_shader_overlay`, `apply_overlay_path`, `Core.ApplicationPath`) are
  opened directly via `OpenOsFileHandle` or converted once via `FromPosixPath`,
  never double-encoded through `ToPosixPath`.
- Reads, stats, deletes, and `file_rename` sources resolve via
  `m_disk_path_overrides` (populated in `Recurse` when raw OS paths differ from
  `ToPosixPath`), then NFC `ToPosixPath`, then on `ENOENT` fallback to NFD
  (`ToPosixNfdPath` for APFS/HFS+ decomposed Cyrillic) and raw CP1251 bytes.
- Files written outside `CLocatorAPI` (atomic `cfg_save`) are re-indexed with
  `FS.rescan_path(dir, false)`.
- `FS`/`EFS` are created by the `init_fs` hook and destroyed by `destroy_fs` on
  the last `Core` reference. `m_files` and `m_disk_path_overrides` are guarded
  by `mutable std::recursive_mutex m_files_lock` (never held across logging /
  `Msg` / `CloseLog` to avoid `logCS <-> VFS` inversion); `m_iLockRescan`
  (`std::atomic<int>`) and `m_rescan_pending` (`std::atomic<bool>`) synchronize
  rescan state so concurrent worker `FS.exist()`/`FS.r_open()`/`FS.r_close()`
  calls (and `mmap` + `rtc_decompress` in `file_from_archive()` outside
  `m_files_lock`) are data-race free; `unload_archive()` erases all entries for
  the archive; `r_close(CStreamReader*&)` nulls the pointer; `FS_DEBUG`
  `g_file_mappings` is guarded by a `std::mutex`.
- Build hygiene: `cxx_std_20` (`PUBLIC`), `-Wall -Wextra -Werror` (`PRIVATE`).

## Verification
- Build: `xr-dev build linux-headless-debug --target xrVfs --jobs 2 --errors-only`
- Graph: `xr-dev graph vfs` → `cmake_links: xrCore, xrMiscMath` (no SDL),
  `forbidden_includes_total: 0`, `has_root_src_include: false`, no singletons.
- Unit tests (`ctest -R vfs`):
  - `vfs_hardening`: `ResolveGameData` precedence table (fake `exists`),
    overlay order, `ResolveConfigSavePath` edge cases, `AtomicWriteFile`,
    `CInifile` inheritance/round-trip, `.db`/`.xdb` archives, `-overlaypath`,
    `GetInitTimeMs()`, and 8-thread concurrent `rtc_compress` `.db` reads.
  - `vfs_encoding`: CP1251 <-> UTF-8 round-trips (`PathEncoding.hpp`), NFD
    folding/decomposition, non-CP1251 OS root prefixes, raw-CP1251 fallback,
    `CLocatorAPI` + `CreateLog`/`RotateLogs` UTF-8 round-trips.
- Live oracle: `-fsltx` golden verify; `cfg_save` with empty name logs
  `! Cannot store config file: empty config file name` and keeps `user.ltx`.
