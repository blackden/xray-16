# L2 `physics` (M3.5 #37): ODE-based physics world, shells, characters and collision.
# Canonical contract `physics/IPhysics.hpp` (+ host contracts IPhysicsWorldHost,
# IPhysicsSkeletonAdapter, IPhysicsDebugSink, PhysicsNetState); the legacy API stays public under
# `include/xrPhysics/` for L3/L4 until M4.1. Depends only on L0 (xrCore, xrVfs, xrMiscMath, xrCDB,
# xrMaterialSystem) + xrODE: no xrEngine / xrAPI / xrSound / xrScriptEngine / render headers.
# Engine services come from the host installed by L3 (`src/xrEngine/PhysicsHost.cpp`); Lua
# bindings and script call wrappers live in L4 (`src/xrGame/*Script.cpp`, `PHScriptCall.*`).
# Target name `xrPhysics` is kept for unmigrated consumers.
add_library(xrPhysics STATIC)

target_sources(xrPhysics PRIVATE
    # Public: service contracts
    include/physics/HitType.hpp
    include/physics/IPhysics.hpp
    include/physics/IPhysicsDebugSink.hpp
    include/physics/IPhysicsGeometry.hpp
    include/physics/IPhysicsShell.hpp
    include/physics/IPhysicsSkeletonAdapter.hpp
    include/physics/IPhysicsWorldHost.hpp
    include/physics/PhysicsNetState.hpp

    # Public: transitional legacy API (L3/L4 include `xrPhysics/*`)
    include/xrPhysics/ActorCameraCollision.h
    include/xrPhysics/CalculateTriangle.h
    include/xrPhysics/CycleConstStorage.h
    include/xrPhysics/DamageSource.h
    include/xrPhysics/DisablingParams.h
    include/xrPhysics/ElevatorState.h
    include/xrPhysics/ExtendedGeom.h
    include/xrPhysics/Geometry.h
    include/xrPhysics/IActivationShape.h
    include/xrPhysics/IClimableObject.h
    include/xrPhysics/IColisiondamageInfo.h
    include/xrPhysics/ICollideValidator.h
    include/xrPhysics/IElevatorState.h
    include/xrPhysics/IPHCapture.h
    include/xrPhysics/IPHStaticGeomShell.h
    include/xrPhysics/IPHWorld.h
    include/xrPhysics/IPhysicsShellHolder.h
    include/xrPhysics/MathUtils.h
    include/xrPhysics/MathUtilsOde.h
    include/xrPhysics/MovementBoxDynamicActivate.h
    include/xrPhysics/PHCharacter.h
    include/xrPhysics/PHCommander.h
    include/xrPhysics/PHDefs.h
    include/xrPhysics/PHDisabling.h
    include/xrPhysics/PHImpact.h
    include/xrPhysics/PHInterpolation.h
    include/xrPhysics/PHIsland.h
    include/xrPhysics/PHItemList.h
    include/xrPhysics/PHObject.h
    include/xrPhysics/PHReqComparer.h
    include/xrPhysics/PHSimpleCalls.h
    include/xrPhysics/PHUpdateObject.h
    include/xrPhysics/PhysicsCommon.h
    include/xrPhysics/PhysicsExternalCommon.h
    include/xrPhysics/PhysicsShell.h
    include/xrPhysics/console_vars.h
    include/xrPhysics/debug_output.h
    include/xrPhysics/icollisiondamagereceiver.h
    include/xrPhysics/matrix_utils.h
    include/xrPhysics/ode_redefine.h
    include/xrPhysics/phvalide.h
    include/xrPhysics/tri-colliderknoopc/__aabb_tri.h
    include/xrPhysics/tri-colliderknoopc/dTriColliderMath.h
    include/xrPhysics/tri-colliderknoopc/dcTriangle.h
    include/xrPhysics/xrPhysics.h

    # Implementation
    src/ActorCameraCollision.cpp
    src/BlockAllocator.h
    src/DisablingParams.cpp
    src/ElevatorState.cpp
    src/ExtendedGeom.cpp
    src/Geometry.cpp
    src/GeometryBits.cpp
    src/GeometryBits.h
    src/IActivationShape.cpp
    src/MathUtils.cpp
    src/MovementBoxDynamicActivate.cpp
    src/PHAICharacter.cpp
    src/PHAICharacter.h
    src/PHActivationShape.cpp
    src/PHActivationShape.h
    src/PHActorCharacter.cpp
    src/PHActorCharacter.h
    src/PHActorCharacterInline.h
    src/PHBaseBodyEffector.h
    src/PHCapture.cpp
    src/PHCapture.h
    src/PHCaptureInit.cpp
    src/PHCharacter.cpp
    src/PHCollideValidator.cpp
    src/PHCollideValidator.h
    src/PHCommander.cpp
    src/PHContactBodyEffector.cpp
    src/PHContactBodyEffector.h
    src/PHDisabling.cpp
    src/PHDynamicData.cpp
    src/PHDynamicData.h
    src/PHElement.cpp
    src/PHElement.h
    src/PHElementInline.h
    src/PHElementNetState.cpp
    src/PHFracture.cpp
    src/PHFracture.h
    src/PHGeometryOwner.cpp
    src/PHGeometryOwner.h
    src/PHInterpolation.cpp
    src/PHIsland.cpp
    src/PHJoint.cpp
    src/PHJoint.h
    src/PHJointDestroyInfo.cpp
    src/PHJointDestroyInfo.h
    src/PHMoveStorage.cpp
    src/PHMoveStorage.h
    src/PHObject.cpp
    src/PHShell.cpp
    src/PHShell.h
    src/PHShellActivate.cpp
    src/PHShellBuildJoint.h
    src/PHShellNetState.cpp
    src/PHShellSplitter.cpp
    src/PHShellSplitter.h
    src/PHSimpleCalls.cpp
    src/PHSimpleCharacter.cpp
    src/PHSimpleCharacter.h
    src/PHSimpleCharacterInline.h
    src/PHSplitedShell.cpp
    src/PHSplitedShell.h
    src/PHStaticGeomShell.cpp
    src/PHStaticGeomShell.h
    src/PHValideValues.h
    src/PHWorld.cpp
    src/PHWorld.h
    src/Physics.cpp
    src/Physics.h
    src/PhysicsExternalCommon.cpp
    src/PhysicsNetState.cpp
    src/PhysicsService.cpp
    src/PhysicsShell.cpp
    src/PhysicsShellAnimator.cpp
    src/PhysicsShellAnimator.h
    src/PhysicsShellAnimatorBoneData.h
    src/ShellHit.cpp
    src/SkeletonAccess.hpp
    src/SpaceUtils.h
    src/StdAfx.h
    src/collisiondamagereceiver.cpp
    src/console_vars.cpp
    src/dRayMotions.cpp
    src/dRayMotions.h
    src/dcylinder/dCylinder.cpp
    src/dcylinder/dCylinder.h
    src/debug_output.cpp
    src/ode_include.h
    src/params.cpp
    src/params.h
    src/ph_valid_ode.h
    src/phvalide.cpp
    src/stdafx.cpp
    src/tri-colliderknoopc/TriPrimitiveCollideClassDef.h
    src/tri-colliderknoopc/dSortTriPrimitive.cpp
    src/tri-colliderknoopc/dSortTriPrimitive.h
    src/tri-colliderknoopc/dTriBox.cpp
    src/tri-colliderknoopc/dTriBox.h
    src/tri-colliderknoopc/dTriCallideK.cpp
    src/tri-colliderknoopc/dTriCollideK.h
    src/tri-colliderknoopc/dTriColliderCommon.h
    src/tri-colliderknoopc/dTriCylinder.cpp
    src/tri-colliderknoopc/dTriCylinder.h
    src/tri-colliderknoopc/dTriList.cpp
    src/tri-colliderknoopc/dTriList.h
    src/tri-colliderknoopc/dTriSphere.cpp
    src/tri-colliderknoopc/dTriSphere.h
    src/tri-colliderknoopc/dxTriList.h
    src/xrPhysics.cpp
)

target_include_directories(xrPhysics
    PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    # Public legacy headers include <ode/*.h> and ODE internals ("ode/ode/src/*.h", PHIsland.h).
    "${XRAY_SOURCE_DIR}/Externals/ode/include"
    "${XRAY_SOURCE_DIR}/Externals"

    PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include/xrPhysics"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_link_libraries(xrPhysics
    PUBLIC
    xrCore
    xrVfs
    xrMiscMath
    xrCDB
    xrMaterialSystem
    xrODE
)

target_compile_definitions(xrPhysics
    PRIVATE
    PURE_DYNAMIC_CAST
)

target_compile_features(xrPhysics PUBLIC cxx_std_20)

target_compile_options(xrPhysics PRIVATE -Wall -Wextra -Werror)

set_target_properties(xrPhysics PROPERTIES
    PREFIX ""
)

target_precompile_headers(xrPhysics
    PRIVATE
    src/StdAfx.h
)
