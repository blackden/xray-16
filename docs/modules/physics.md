# Module: physics (Layer L2)

## Purpose
Rigid-body physics of the engine on ODE: the physics world and its fixed-step
integration, shells/elements/joints built from skeletons, character movement
controllers, capture, collision against level geometry and ray motions —
behind one service interface, `xray::physics::IPhysics`. CMake `STATIC` target
`xrPhysics` (name kept for unmigrated L3/L4 consumers), sources in
`src/physics/` (moved from `src/xrPhysics/`, M3.5 #37).

## Allowed Dependencies
- Lower layers (`PUBLIC`): L0 `core` (`xrCore`), `vfs` (`xrVfs`), `math`
  (`xrMiscMath`), `cdb` (`xrCDB`: `CObjectSpace`, `ISpatial_DB`, triangles),
  `materials` (`xrMaterialSystem`: `GMLib`, material pairs).
- External libraries (`PUBLIC`): `xrODE` (`Externals/ode`; public legacy
  headers include `<ode/*.h>` and `ode/ode/src/*.h`).
- Forbidden: L1 `platform`, L2 peers (`render` — incl. `Include/xrRender`
  `IKinematics`, `audio`/`xrSound`, `scripting`/`xrScriptEngine`, `ui_core`),
  L3 `xrEngine` (`Device`, `pureFrame`, `CObject`, `CCameraBase`, `GameFont`),
  L4 `xrGame`/`xrServerEntities` (`smart_cast`, `alife_space.h`,
  `PHNetState`), `xrAPI`/`GEnv`, `imgui`, `${XRAY_SOURCE_DIR}/src` root includes.
- Build flags: `cxx_std_20` (`PUBLIC`), `-Wall -Wextra -Werror` (`PRIVATE`),
  `PURE_DYNAMIC_CAST`.

## Public Contract (`include/`)
- `physics/IPhysics.hpp` (canonical): `IPhysics` — `InstallHost()`, `Host()`,
  `CreateWorld(mt, CObjectSpace*, CObjectList*)`, `DestroyWorld()`, `World()`;
  `PhysicsHostServices {world, skeleton}`; `GetPhysics()`; `WorldHost()`,
  `SkeletonAdapter()` (installed services, `R_ASSERT` when missing).
  `CreateWorld()` `R_ASSERT`s both host services, a non-null space and no
  existing world (Release too); `DestroyWorld()` is a no-op without a world.
- `physics/IPhysicsWorldHost.hpp`: frame clock (`FrameTimeDelta`,
  `TimeGlobal`, `TimeGlobalMs`), `IPhysicsFrameListener` registration on the
  main or `mt` frame sequence, `SpatialSpace()` (`STYPE_PHYSIC`), game object
  lookups (`FindObject`, `AsShellHolder`, `ObjectKinematics`). Game objects
  (`IGameObject`, `CObjectList`) stay opaque.
- `physics/IPhysicsSkeletonAdapter.hpp`: bone operations on an opaque
  `IKinematics` (`LL_GetBoneInstance`, `LL_GetData`, `GetBoneData`,
  `LL_GetTransform`, `LL_BoneID`, `CalculateBones`, …; names mirror
  `IKinematics`). Bone data types are L0 (`core/Animation/Bone.hpp`).
- `physics/IPhysicsDebugSink.hpp`: `IPhysicsDebugSink` (= legacy
  `IDebugOutput`), `SetDebugSink()`, `DebugSink()`; DEBUG builds only.
- `physics/PhysicsNetState.hpp`: `SPHNetState` / `SPHBonesData`
  (`PhysicsNetState`, `PhysicsBonesNetState`) with `NET_Packet`/`IReader`
  (de)serialization, `CPHSynchronize`. `xrServerEntities/PHNetState.h` and
  `PHSynchronize.h` forward here.
- `physics/IPhysicsShell.hpp`, `physics/IPhysicsGeometry.hpp`: read-only shell
  views for L3 (moved from `xrEngine/`; the old paths forward here).
- `physics/HitType.hpp`: forward-declared `ALife::EHitType` and the two values
  physics raises (`hit_type::strike`, `hit_type::explosion`); L4
  `static_assert`s them against `alife_space.h`.
- `xrPhysics/*.h` (transitional, for L3/L4 until M4.1): the transitive closure
  of what `xrGame` includes — `IPHWorld.h`, `PhysicsShell.h`, `PHCharacter.h`,
  `IPhysicsShellHolder.h`, `ActorCameraCollision.h` (`ActorCameraFrame`
  replaces `CCameraBase`), `PHSimpleCalls.h`, `debug_output.h`, … Everything
  else (`PHWorld.h`, `PHShell.h`, `PHElement.h`, colliders) is private in `src/`.

## Engine wiring (M3.5 #37)
- L3 `src/xrEngine/PhysicsHost.cpp` implements `IPhysicsWorldHost` over
  `CRenderDevice` (clock, `AddSeqFrame`), `g_pGamePersistent->SpatialSpacePhysic`
  and `CObjectList`, and `IPhysicsSkeletonAdapter` over render `IKinematics`.
  `CEngine::Initialize()` installs both before the game module loads and sets
  `EngineContext::physics`; `CEngine::Destroy()` removes them.
- L4 keeps calling `create_physics_world()` / `physics_world()`; `IPhysics`
  wraps them (same world), but only `CreateWorld()` checks the host services.
- L4 owns what needs L3/L4 types: Lua bindings (`src/xrGame/PhysicsScriptExport.cpp`:
  `physics_world`, `physics_shell`, `physics_element`, `physics_joint`,
  `phcondition_*`, `phaction_constforce`, `level.physics_world()`), the luabind
  call wrappers (`src/xrGame/PHScriptCall.*`), the debug sink
  (`src/xrGame/PHDebug.cpp`) and the statistics text
  (`CGamePersistent::DumpStatistics` reads `IPHWorld::GetStats()`).

## Invariants & Ownership
- One world at a time, created and destroyed on the main thread; the host is
  installed before `CreateWorld()` and must not change while a world exists.
- `CPHWorld` ticks only through `IPhysicsFrameListener::OnPhysicsFrame()`;
  with `mt` it runs on the engine's parallel frame sequence (`seqFrameMT`).
- `IKinematics*` is never dereferenced inside physics: private
  `src/SkeletonAccess.hpp` (`skel(K).…`) routes every bone call to the adapter.
- `CPhysicsShell` / `CPHCharacter` objects are owned by their L4 shell holders;
  physics owns ODE bodies, joints, geoms and the contact group.

## Verification
- Unit tests: `ctest -L physics` (`tests/physics/physics_world_test.cpp`,
  label `l2`): host install/remove, world create → host-driven frames → steps →
  freeze → destroy (main and `mt`, twice), net state exact and `q8` round
  trips, bones data, `HitType` values. Fake host; no engine, render or data.
- Layer graph: `xr-dev graph physics` — `0` forbidden includes, `0` singleton
  references, `has_root_src_include: false`.
- Build: `xr-dev build linux-headless-debug --target xrPhysics --target xrEngine
  --errors-only`.

## Open items
- M4.1: L4 moves to `IPhysics`; the `xrPhysics/*.h` closure shrinks to
  contracts; `PhysicsNetState` loses its L4 type names.
- No sound contract is needed today: physics never plays sounds
  (`CPHSoundPlayer` is an opaque L4 type behind `IPhysicsShellHolder`).
