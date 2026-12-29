# Module: cdb (Layer L0)

## Purpose
Collision database: static triangle models (`CDB::MODEL`, OPCODE AABB tree),
ray/box/frustum colliders, the dynamic spatial tree (`ISpatial_DB`) and the
level object space (`CObjectSpace`: static `level.cform` + dynamic objects).
CMake `STATIC` target `xrCDB` (`src/cdb/`). Knows nothing about game objects,
rendering, fonts or `GEnv`.

## Allowed Dependencies
- Lower layers: L0 `math` (`PUBLIC xrMiscMath`), L0 `core` (`PUBLIC xrCore`:
  `IReader`, `FS`, `Lock`, `CStatTimer`, `xrPool`, `Msg`, `Core.Params`;
  `PUBLIC` because `include/cdb/*.h` include `xrCore` headers).
- External libraries: OPCODE (`PRIVATE xrOPCODE`, via `${XRAY_SOURCE_DIR}/Externals`),
  `sse2neon` on ARM. Tracy `ZoneScoped` arrives through `xrCore`.
- Forbidden: `xrAPI`/`GEnv`, `Include/xrRender` (L2), `xrEngine` (L3),
  `xrGame` (L4), `Externals/imgui`, `${XRAY_SOURCE_DIR}/src` in its own CMake.
  `Common/Noncopyable.hpp`, `Common/FSMacros.hpp`, `Common/LevelStructure.hpp`
  and `xrCore/*` are reached through `xrCore`'s transitional `PUBLIC` src root
  (`TODO(M2.2 #24)`).

## Public Contract (`include/cdb/`)
- `xrCDB.h`: `CDB::MODEL` (build/serialize/deserialize, cache CRC),
  `CDB::COLLIDER`, `CDB::RESULT`, `CDB::TRI`, `CDB::Collector`, `TestRayTri`.
- `xrXRC.h`: `xrXRC` — timed wrapper over `COLLIDER`; public `Stats`
  (`ColliderStatistics`: `FrameStart()`/`FrameEnd()`, `RayPs`, `BoxPs`) and
  `Name()`. `thread_local xrXRC XRC` provides per-thread collider isolation.
  Formatting of stats is the caller's job (renderer: `DumpXrcStatistics` in
  `Layers/xrRender/HOM.cpp`).
- `Frustum.h`: `CFrustum`, `sPoly`. `Intersect.hpp`: OBB/sphere/box tests.
- `ISpatial.h`: `ISpatial` (with `dcast_GameObject/FeelSound/Renderable/Light`
  and default `dcast_CForm() → nullptr`), `SpatialBase`, `ISpatial_DB`
  (`q_box`, `q_ray`, `q_frustum`), `STYPE_*`, `IRender_Sector`/`IRender_Portal`.
- `ICollisionForm.h`: `ECollisionFormType`, abstract `ICollisionForm`
  (`_RayQuery`, `Owner`, `Type`, bounds). Concrete forms (`CCF_Skeleton`,
  `CCF_EventBox`, `CCF_Shape`) stay in `xrEngine/xr_collide_form.h`.
- `xr_collide_defs.h`: `collide::ray_defs`, `rq_result(s)`, `rq_target`, callbacks.
- `xr_area.h`: `CObjectSpace` (`Load`, `RayTest`, `RayPick`, `RayQuery`,
  `BoxQuery`, `GetNearest`) and `IObjectSpaceDebugRender`
  (`dbgRender`, `dbgReserveSphere`, `dbgAddSphere`) with
  `SetDebugRender()`/`GetDebugRender()`.

## Upper-layer Hooks
- `CGameObject::dcast_CForm()` (`xrGame/GameObject.h`) returns `GetCForm()`;
  object-space ray queries use only `ISpatial::dcast_CForm()` and
  `ICollisionForm::Owner()` (pointer identity only, `IGameObject` stays opaque).
- `IObjectSpaceRender` (`Include/xrRender/ObjectSpaceRender.h`, DEBUG) derives
  from `IObjectSpaceDebugRender`; `CLevel` creates it through the render
  factory and injects it with `ObjectSpace.SetDebugRender()`, clearing it in
  `~CLevel`.

## Invariants & Ownership
- `CObjectSpace` does not own the debug render sink; with no sink the debug
  calls are no-ops (dedicated/headless).
- `CObjectSpaceData::xrc`, `r_temp`, `r_spatial` are `thread_local`.
- `ISpatial_DB` (#135) uses `mutable std::shared_mutex cs`: `initialize`,
  `insert`, `remove`, and `update` take `std::unique_lock`; `q_ray`, `q_box`
  (`q_sphere`), and `q_frustum` take `std::shared_lock` and pass the caller's
  output vector directly into stack walkers instead of mutating `q_result`.
  `Stats.Query` is updated only on worker 0 (or when `TaskScheduler` is null).
- `ISpatial_DB::insert` fatals in DEBUG on invalid spheres, logging the
  `STYPE_*` mask, whether the spatial is a game object, centre and radius.
- `CDB::MODEL` cache: `cdb_cache/<level>/objspace.bin` or embedded in
  `level.cform`; disabled by `-no_cdb_cache`. `CObjectSpace::Static` is backed
  by `std::shared_ptr<CDB::MODEL>` with thread-safe `CDB::LevelModelCache`
  keyed by `(level_key, cform_crc32, materials_crc32)` (`0 B` extra on
  `Low8GiB`, `256 MiB` prior-level LRU on `Standard16GiBPlus` per
  `ClassifyMemoryBudgetTier(QueryPhysicalMemoryBytes())`).
- Build hygiene: `cxx_std_20` (`PUBLIC`), `-Wall -Wextra -Werror` (`PRIVATE`).

## Verification
- Build: `xr-dev build linux-headless-debug --target xrCDB --jobs 2 --errors-only`
- Graph: `xr-dev graph cdb` → `cmake_links: xrMiscMath, xrCore, xrOPCODE`,
  `forbidden_includes_total: 0`, `has_root_src_include: false`, no singletons.
- Unit tests: `ctest -R cdb` (`cdb_raycast`, including 8-thread concurrent
  `ISpatial_DB` `q_ray`/`q_box`/`q_frustum` and 4-thread `thread_local XRC`
  isolation checks).
- Live oracle: CoP level load — bullets hit walls/NPCs, actor collides, AI
  `GetNearest` works (manual check on a desktop build).
