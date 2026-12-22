# Module: materials (Layer L0)

## Purpose
Reads the game material library `gamemtl.xr` (`SGameMtl`, `SGameMtlPair`,
`CGameMtlLibrary`, global `GMLib`) into plain data: physics/shoot/acoustic
factors and, per material pair, the *names* of sounds, particles and
wallmarks. CMake `STATIC` target `xrMaterialSystem` (`src/materials/`).
It never creates sounds, shaders or other media.

## Allowed Dependencies
- Lower layers: L0 `math` (`PUBLIC xrMiscMath`), L0 `core` (`PUBLIC xrCore`:
  `IReader`, `FS`, `shared_str`, `Flags32`, `_GetItem`, `crc32`, `R_ASSERT`;
  `PUBLIC` because `include/materials/GameMtlLib.h` includes `xrCore` headers).
- External libraries: none (Tracy `ZoneScoped` arrives through `xrCore`).
- Forbidden: `xrAPI`/`GEnv`, `xrSound` (L2), `Include/xrRender` (L2),
  `xrEngine` (L3), `xrGame` (L4), `${XRAY_SOURCE_DIR}/src` in its own CMake.
  `Common/FSMacros.hpp` (`_game_data_`) is reached through `xrCore`'s
  transitional `PUBLIC` src root (`TODO(M2.2 #24)`).

## Public Contract (`include/materials/`)
- `GameMtlLib.h`:
  - `SGameMtl` — material flags (`flBreakable` … `flSlowDown`), physics and
    acoustic factors; `Load(IReader&)` returns the detected `EGameMtlVersion`.
  - `SGameMtlPair` — `GetMtl0/1`, `GetID`, `GetParent`, `OwnProps`, and pure
    name lists filled by `Load(IReader&)`:
    `BreakingSoundNames`, `StepSoundNames`, `CollideSoundNames`
    (each `<= GAMEMTL_SUBITEM_COUNT + 2`), `CollideParticles`,
    `CollideMarkNames` (each `<= GAMEMTL_SUBITEM_COUNT`), all `xr_vector<shared_str>`.
  - `CGameMtlLibrary` — `Load()`/`Unload()`, lookup by name/ID/index,
    `GetMaterialPairByIndices(u16, u16)`, `FirstMaterialPair()`/`LastMaterialPair()`,
    `GetLibraryVersion()`, `GetLibraryCrc32()`.
  - `GMLib` — process-wide library instance (defined in `src/GameMtlLib.cpp`).

## Media Instantiation (outside this module)
- `src/xrGame/GameMtlMedia.{h,cpp}` builds `SGameMtlPairMedia`
  (`BreakingSounds`, `StepSounds`, `CollideSounds` as `ref_sound`,
  `CollideMarks` as `FactoryPtr<IWallMarkArray>`) for every pair, indexed by
  `SGameMtlPair::GetID()`; access via `GMLibMedia.Get(pair)`.
- Callers: `step_manager.cpp`, `PHSoundPlayer.cpp`, `material_manager.cpp`,
  `Level_bullet_manager_firetrace.cpp`, `physics_game.cpp`,
  `ai/monsters/poltergeist/poltergeist_ability.cpp`.

## Invariants & Ownership
- Lifecycle (`xrGame/GamePersistent.cpp`):
  `OnAppStart`: `GMLib.Load()` → `GMLibMedia.Load(GMLib)`;
  `OnAppEnd`: `GMLibMedia.Unload()` → `GMLib.Unload()`.
  Media must never outlive the pairs it was built from.
- `GMLib.Load()` is single-threaded (see comment at the call site: parallel
  load crashes on Linux).
- `CGameMtlLibrary` owns `SGameMtl*`/`SGameMtlPair*` (`xr_new`/`xr_delete`);
  pointers stay valid between `Load()` and `Unload()`.
- Only `GAMEMTL_VERSION_COP` files are accepted.
- Build hygiene: `cxx_std_20` (`PUBLIC`), `-Wall -Wextra -Werror` (`PRIVATE`).

## Verification
- Build: `xr-dev build linux-headless-debug --jobs 2 --errors-only`
- Graph: `xr-dev graph materials` → `cmake_links: xrMiscMath, xrCore`,
  `forbidden_includes_total: 0`.
- Unit tests: none yet (`ctest -R materials` planned: parse a minimal `gamemtl.xr`).
- Live oracle: CoP level load — step, bullet-impact and collision sounds and
  wallmarks present (manual check on a desktop build).
