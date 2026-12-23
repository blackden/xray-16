// L2 `physics` service front end (M3.5 #37): IPhysics over the legacy CPHWorld.

#include "StdAfx.h"

#include "physics/IPhysics.hpp"

#include "IPHWorld.h"

namespace xray::physics
{
namespace
{
class PhysicsService final : public IPhysics
{
public:
    void InstallHost(const PhysicsHostServices& services) noexcept override
    {
        VERIFY2(!physics_world(), "physics: host services changed while a world exists");
        m_host = services;
    }

    [[nodiscard]] const PhysicsHostServices& Host() const noexcept override { return m_host; }

    IPHWorld* CreateWorld(bool mt, CObjectSpace* space, CObjectList* objects) override
    {
        // R_ASSERT (not VERIFY): Release builds must stop here instead of dereferencing null
        // host services inside the world step.
        R_ASSERT2(m_host.world, "physics: CreateWorld() without an installed world host");
        R_ASSERT2(m_host.skeleton, "physics: CreateWorld() without an installed skeleton adapter");
        R_ASSERT2(space, "physics: CreateWorld() without an object space");
        R_ASSERT2(!physics_world(), "physics: CreateWorld() while a world exists");
        create_physics_world(mt, space, objects);
        IPHWorld* world = physics_world();
        R_ASSERT2(world, "physics: world creation failed");
        return world;
    }

    void DestroyWorld() override
    {
        if (physics_world()) // idempotent: the legacy destroy_physics_world() dereferences the world
            destroy_physics_world();
    }

    [[nodiscard]] IPHWorld* World() noexcept override { return physics_world(); }

private:
    PhysicsHostServices m_host{};
};

PhysicsService& Service() noexcept
{
    static PhysicsService service;
    return service;
}
} // namespace

IPhysics& GetPhysics() noexcept
{
    return Service();
}

IPhysicsWorldHost& WorldHost() noexcept
{
    IPhysicsWorldHost* host = Service().Host().world;
    R_ASSERT2(host, "physics: no world host installed");
    return *host;
}

IPhysicsSkeletonAdapter& SkeletonAdapter() noexcept
{
    IPhysicsSkeletonAdapter* skeleton = Service().Host().skeleton;
    R_ASSERT2(skeleton, "physics: no skeleton adapter installed");
    return *skeleton;
}
} // namespace xray::physics
