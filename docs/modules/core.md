# Module: core (Layer L0)

## Purpose
Engine kernel: `xrCore` singleton (`Core`: params, user/app names, init order),
memory (`xrMemory`, mimalloc), strings (`shared_str`, `xr_trims`, CP1251/UTF-8),
debug/crash handling (`xrDebug`), logging with rotation, in-memory and abstract
streams (`IReader`/`IWriter`, `CMemoryWriter`), compression, crypto, threading.
CMake `STATIC` target `xrCore` (`src/core/`). Knows nothing about `CLocatorAPI`,
`CInifile` or any game/render code: file access goes through `core::VfsHooks`,
GUI-session services (clipboard, dialogs, event pump) through
`core::PlatformHooks`. No SDL since M2.4 (#26).

## Allowed Dependencies
- Lower layers: L0 `math` (`PUBLIC xrMiscMath`).
- External libraries: `pthread` (`PUBLIC`), `mimalloc`, `xrLzokay` (MIT, `Externals/lzokay`), `libjpeg`
  (`PRIVATE`), Tracy headers.
- Forbidden: SDL (any version; SDL3 lives in L1 `platform`), `vfs` (inverted
  through `VfsHooks`), `platform` (inverted through `PlatformHooks`),
  `xrAPI`/`GEnv`, L1–L4 headers, `Externals/imgui`, `${XRAY_SOURCE_DIR}/src`
  root includes.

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
- `PlatformHooks.h` (M2.4): `core::PlatformHooks` (`set_clipboard_text`,
  `get_clipboard_text`, `show_message`, `last_error`, `pump_events`),
  `SetPlatformHooks()`, `PlatformLastError()`. Filled by
  `IPlatform::InstallCoreHooks()`; all `nullptr` = headless (empty clipboard,
  dialogs to stderr, no pumping).
- `Text/StringConversion.hpp`: `StringFromUTF8`/`StringToUTF8(s, locale)`;
  `Cp1251Locale()` (#27) — CP1251 regardless of the user's locale (clipboard).
- `OsPaths.h` (M2.4): `core::GetExecutableDir()`, `core::GetUserPrefDir()` —
  pure POSIX/Darwin replacements for `SDL_GetBasePath`/`SDL_GetPrefPath`,
  trailing `/`.
- `FS.h`: `IReader`, `IWriter`, `CMemoryWriter`, `CTempReader`, chunk helpers.
- `Containers/FixedMap.h`: `xr_fixed_map<K, T>` — non-trivial `resize()` invokes
  `~value_type()` on `[nodes, nodes + limit)` before deallocation, `add()` resets
  `second = T{}` on `clear()`-reused slots, and `key_less` uses `std::less<K>`
  with `NaN`-safe strict weak ordering for floating-point keys.
- `xrDebug.h`, `xrMemory.h`, `xrstring.h`, `Threading/*`, `Compression/*`,
  `Crypto/*`, `Animation/*`, `PostProcess/*`, `Media/Image.hpp`.
- `Threading/TaskManager.hpp`, `Task.hpp`, `ParallelFor.hpp` (#135): lock-free
  Chase-Lev work-stealing deque (`4096` slots, atomic-edge sync for TSan/ARM64),
  lock-free published worker snapshot table for stealing, startup barrier in
  `SpawnThreads()`, epoch + `condition_variable` batch wakeup with
  `TaskManager::WakeAllWorkers()` (also called by `Pause(false)`),
  idempotent `Drain()` / `Shutdown()` teardown (called by `~CApplication()`
  before engine/platform teardown), right-spine Cilk-style `ParallelFor`
  splitting (`N - 1` allocations), and unconditional placement-new in `Task`
  for stateless lambdas.
- `xrDebug.h`: `IWindowHandler::GetApplicationWindow()` returns `void*`
  (opaque backend window, parent of error dialogs); `xrDebug::Fail()` aborts
  via `OnFatalError()` + `FlushLog()` + `StopWatchdog()` + `_exit(1)` when
  `!DebuggerIsPresent()` (prevents macOS `SIGTRAP`/`TX` hang), reserving
  `DEBUG_BREAK` for attached debuggers (#51).
- `Debug/FlightRecorder.h` (#71): lock-free 64-slot x 96-byte ring buffer
  (`RecordFlightEvent`, `DumpFlightRecorder`, `ResetFlightRecorderForTests`),
  zero heap allocations, no mutex/locale, Apple Clang & TSan safe. `xrCore`
  records `EngineInit` (`Initialize`) and `Shutdown` (`_destroy`).
- `xrDebug` Release crash shield (#71): `OnThreadSpawn()` installs `SIGSEGV`
  outside `#ifdef DEBUG` for all non-ASan builds with an `atomic_flag`
  re-entrancy guard, `SIG_DFL` reset, and async-signal-safe `STDERR_FILENO`
  `FlightRecorder` dump before `handler_base`; `GatherInfo()` dumps all 64
  events to `Log()` and reserves `>= 512` bytes of headroom in `assertionInfo`
  so `Fail()` appends never trip `strcat_s`.
- `xrDebug.h` main-thread hang watchdog (M3.7 #39; #63, #75), POSIX, no-op
  elsewhere: `SetMainThread()` (called by `Initialize()`; installs the
  `SIGUSR1` handler with `sa_flags = 0`, no `SA_RESTART`), `Heartbeat()`
  (lock-free counter, once per main-loop tick and per shutdown phase),
  `StartWatchdog(u32 timeoutSec)` (`0` = off, second call ignored),
  `StopWatchdog()` (joins the thread; `Finalize()` calls it). Stall for
  `timeoutSec` → stderr line + `pthread_kill(main, SIGUSR1)` (blocking
  syscall returns `EINTR`) → 2 s grace → `_exit(128 + SIGKILL)`.
- `include/xrCore/*.h`: one-line legacy forwarders to `core/*` (transitional).

## Invariants & Ownership
- Init order: `xray::vfs::RegisterCoreHooks()` → `Core.Initialize(...)`. A
  missing hook asserts in `core::vfs_access` (wiring bug), except in
  `CreateLog`: without `update_path` the name stays relative (or under
  `SetLogDirectory`), without `w_open` the log stays in memory only.
- `CreateLog` calls `RotateLogs` before opening the new log; rotation runs
  behind `CLocatorAPI`'s back on purpose (log files are never read via `FS`).
- Log state (`LogFile`, `LogWriter`) is guarded by `logCS`; `Msg` is thread-safe.
- `PlatformHooks` are installed after `IPlatform::Initialize` and cleared by
  `IPlatform::Shutdown`; code running before/after (early asserts, tools) gets
  the headless fallbacks, never a dangling SDL call.
- `str_container::dock(pcstr)` returns an entry with an already-acquired
  reference (`dwReference >= 1`) under `impl->cs` (or `nullptr` for `nullptr`),
  preventing `str_container::clean()` UAF races; `shared_str::_set(pcstr)`
  adopts that reference directly before `_dec()`.
- Shared containers (`smem_container`, `motions_container`, `shared_container<T>`)
  guard lookup/insertion/eviction/dump with per-container `Lock`s and return
  `dock()` entries with an atomic refcount already acquired (`>= 1`, `acq_rel` on
  hit, `1` on insert); wrappers (`ref_smem`, `shared_motions`, `shared_item`)
  adopt `dock()` results without re-incrementing.
- `xr_resource` (`resptr_base`), `intrusive_base` (`intrusive_ptr`),
  `smem_value`, `motions_value`, and `shared_value` use `std::atomic` refcounts
  with `relaxed` acquire / `acq_rel` release, copy-safe base semantics (copies
  start at `0`, copy-assignment preserves live refcounts), and self-/child-
  replacement-safe pointer `operator=`.
- Compression & Crypto: dead MP `PPMd` and `rtc9_*` are removed; LZO1X
  (`rtc_*` / `lzo_*`) uses `xrLzokay`; `LzHuf` (`_compressLZ`/`_decompressLZ`)
  is stateless (per-call heap `LzHufContext`); `trivial_encryptor` precomputes
  immutable `russian`/`worldwide` lookup tables at construction (`encode`/`decode`
  are `const` and race-free).
- `CEventNotifier::ExecuteCallbacks` snapshots active callbacks under `m_lock`
  and invokes `ProcessEvent()` outside `m_lock`; `pauseMngr` guards `m_timers`
  with `std::mutex` + in-flight pause barrier while running `t->Pause(b)`
  outside the lock; `out_of_memory_handler()` null-checks `g_pStringContainer`
  and `g_pSharedMemoryContainer`.
- Build hygiene: `cxx_std_20` (`PUBLIC`), `-Wall -Wextra -Werror` (`PRIVATE`);
  whole tree gets `-fstack-protector-strong` (#64,
  `cmake/XRay.Compiler.GNULike.cmake`).

## Verification
- Build: `xr-dev build linux-headless-debug --target xrCore --jobs 2 --errors-only`
- Graph: `xr-dev graph core` → `cmake_links: pthread, xrMiscMath` (no SDL),
  `forbidden_includes_total: 0`, `has_root_src_include: false`, no singletons.
- Unit tests: `ctest -R core` (`core_hardening`, `core_flight_recorder`, UTF-8/CP1251).
- Live oracle: `-unique_logs` and plain runs keep ≤ 5 logs in `$logs$`.
- Watchdog oracle: `-watchdog 2` plus a main-thread stall → `==> WATCHDOG:`
  lines on stderr, then exit code 137.
