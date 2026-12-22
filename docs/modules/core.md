# Module: core (Layer L0)

## Purpose
Engine kernel: `xrCore` singleton (`Core`: params, user/app names, init order),
memory (`xrMemory`, mimalloc), strings (`shared_str`, `xr_trims`, CP1251/UTF-8),
debug/crash handling (`xrDebug`), logging with rotation, in-memory and abstract
streams (`IReader`/`IWriter`, `CMemoryWriter`), compression, crypto, threading.
CMake `STATIC` target `xrCore` (`src/core/`). Knows nothing about `CLocatorAPI`,
`CInifile` or any game/render code: file access goes through `core::VfsHooks`.

## Allowed Dependencies
- Lower layers: L0 `math` (`PUBLIC xrMiscMath`).
- External libraries: `pthread`, `SDL2` (`PUBLIC`, `TODO(M2.4 #26)`: move to L1
  `platform`), `mimalloc`, `LZO`, `libjpeg` (`PRIVATE`), Tracy headers.
- Forbidden: `vfs` (inverted through `VfsHooks`), `xrAPI`/`GEnv`, L1–L4 headers,
  `Externals/imgui`, `${XRAY_SOURCE_DIR}/src` root includes.

## Public Contract (`include/core/`, plus `include/Common/`, `include/xrCommon/`)
- `xrCore.h`: `xrCore` / `Core` — `Initialize(app, cmdline, init_fs, fs_fname)`,
  `Params`, `ApplicationPath`, `UserName`.
- `VfsHooks.h`: `core::VfsHooks` (`r_open`, `w_open`, `exist`, `update_path`,
  `file_rename`, `init_fs`, `destroy_fs`), `SetVfsHooks()`. Filled by
  `xray::vfs::RegisterCoreHooks()` before `Core.Initialize`.
- `log.h`: `Msg`/`Log`, `SetLogCB`, `CreateLog`, `CloseLog`, `FlushLog`,
  - `RotateLogs(logDir, base, maxKeep = 5)` (#209) — pure `std::filesystem`;
    numbered set `<base>.log` → `.log.1` … `.log.<maxKeep-1>` (oldest deleted,
    legacy `<base>.bkp` removed); `-unique_logs` set
    `<base>_dd-mm-yy_HH-MM-SS.log` pruned by mtime to the newest `maxKeep-1`.
    At most `maxKeep` logs per set once the new log is open.
  - `SetLogDirectory(dir)` — explicit log dir, overrides the `$logs$` alias.
- `xr_trims.h`: `_GetItem`, `_GetItems`, `_SetPos`, `_Trim*`, `_ReplaceItem`,
  `_CopyVal(src, dst, dst_size, sep)` (#59) — bounded, always NUL-terminated,
  no-op for `dst == nullptr || dst_size == 0`. `_GetItem(…, dst, dst_size, …)`
  uses it, so a long LTX item is truncated instead of overflowing `dst`.
- `FS.h`: `IReader`, `IWriter`, `CMemoryWriter`, `CTempReader`, chunk helpers.
- `xrDebug.h`, `xrMemory.h`, `xrstring.h`, `Threading/*`, `Compression/*`,
  `Crypto/*`, `Animation/*`, `PostProcess/*`, `Media/Image.hpp`.
- `include/xrCore/*.h`: one-line legacy forwarders to `core/*` (transitional).

## Invariants & Ownership
- Init order: `xray::vfs::RegisterCoreHooks()` → `Core.Initialize(...)`. A
  missing hook asserts in `core::vfs_access` (wiring bug), except in
  `CreateLog`: without `update_path` the name stays relative (or under
  `SetLogDirectory`), without `w_open` the log stays in memory only.
- `CreateLog` calls `RotateLogs` before opening the new log; rotation runs
  behind `CLocatorAPI`'s back on purpose (log files are never read via `FS`).
- Log state (`LogFile`, `LogWriter`) is guarded by `logCS`; `Msg` is thread-safe.
- Build hygiene: `cxx_std_20` (`PUBLIC`), `-Wall -Wextra -Werror` (`PRIVATE`);
  whole tree gets `-fstack-protector-strong` (#64,
  `cmake/XRay.Compiler.GNULike.cmake`).

## Verification
- Build: `xr-dev build linux-headless-debug --target xrCore --jobs 2 --errors-only`
- Graph: `xr-dev graph core` → `cmake_links: pthread, xrMiscMath`,
  `forbidden_includes_total: 0`, `has_root_src_include: false`, no singletons.
- Unit tests: none in CTest yet; planned `ctest -R core`: `RotateLogs` on a temp
  dir (numbered shift, `.bkp` removal, timestamped pruning, foreign user files
  untouched), `_CopyVal`/`_GetItem` truncation at `dst_size`.
- Live oracle: `-unique_logs` and plain runs keep ≤ 5 logs in `$logs$`.
