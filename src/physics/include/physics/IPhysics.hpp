#pragma once

// L2 `physics` (M3.5 #37): canonical service contract of the ODE-based physics world.
//
// Depends only on L0 (xrCore, xrCDB, xrMaterialSystem, xrMiscMath) + xrODE. Everything the world
// needs from the engine comes through the host services below (IPhysicsWorldHost,
// IPhysicsSkeletonAdapter), installed by L3 before the first world is created. The legacy API
// (`xrPhysics/*.h`: IPHWorld, CPhysicsShell, CPHCharacter, ...) stays public for L4 (`xrGame`)
// until M4.1. Script bindings live in L4 (`src/xrGame/*Script.cpp`).

#include "physics/IPhysicsSkeletonAdapter.hpp"
#include "physics/IPhysicsWorldHost.hpp"

class IPHWorld;
class CObjectSpace;
class CObjectList;

namespace xray::physics
{
struct PhysicsHostServices
{
    IPhysicsWorldHost* world{};
    IPhysicsSkeletonAdapter* skeleton{};
};

class IPhysics
{
public:
    virtual ~IPhysics() = default;

    // Installs (or, with an empty table, removes) the engine services. Main thread, while no
    // world exists.
    virtual void InstallHost(const PhysicsHostServices& services) noexcept = 0;
    [[nodiscard]] virtual const PhysicsHostServices& Host() const noexcept = 0;

    // Creates the single physics world over the level's static geometry (`objects` may be
    // nullptr when no object lookups are needed). R_ASSERTs an installed world host and skeleton
    // adapter, a non-null `space` and no existing world; never returns nullptr.
    virtual IPHWorld* CreateWorld(bool mt, CObjectSpace* space, CObjectList* objects) = 0;
    // Destroys the world; no-op without one.
    virtual void DestroyWorld() = 0;
    [[nodiscard]] virtual IPHWorld* World() noexcept = 0;
};

// The process-wide physics service (owned by the physics module). It wraps the legacy free
// functions create_physics_world()/physics_world()/destroy_physics_world() (`xrPhysics/IPHWorld.h`),
// which still own the world: both paths see the same world, but only CreateWorld() checks the
// installed host services.
[[nodiscard]] IPhysics& GetPhysics() noexcept;

// Installed host services; R_ASSERT when missing. For physics internals and L3/L4 adapters.
[[nodiscard]] IPhysicsWorldHost& WorldHost() noexcept;
[[nodiscard]] IPhysicsSkeletonAdapter& SkeletonAdapter() noexcept;
} // namespace xray::physics
