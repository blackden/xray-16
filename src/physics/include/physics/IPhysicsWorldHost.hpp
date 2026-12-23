#pragma once

// L2 `physics` (M3.5 #37): what the physics world needs from the engine that runs it.
//
// Implemented by L3 (`src/xrEngine/PhysicsHost.cpp`, backed by CRenderDevice, IGame_Persistent
// and CObjectList) and installed through xray::physics::GetPhysics().InstallHost(). Tests install
// a fake. Physics never includes xrEngine headers: game objects and object lists stay opaque.

#include "xrCore/xr_types.h"

class IGameObject;
class IKinematics;
class IPhysicsShellHolder;
class ISpatial_DB;
class CObjectList;

namespace xray::physics
{
// Per-frame tick of the physics world (CPHWorld). The host calls OnPhysicsFrame() once per
// engine frame between AddFrameListener() and RemoveFrameListener().
class IPhysicsFrameListener
{
public:
    virtual ~IPhysicsFrameListener() = default;
    virtual void OnPhysicsFrame() = 0;
};

class IPhysicsWorldHost
{
public:
    virtual ~IPhysicsWorldHost() = default;

    // Clock of the current engine frame.
    [[nodiscard]] virtual float FrameTimeDelta() const noexcept = 0; // seconds
    [[nodiscard]] virtual float TimeGlobal() const noexcept = 0;     // seconds
    [[nodiscard]] virtual u32 TimeGlobalMs() const noexcept = 0;

    // `mt`: tick on the engine's secondary (parallel) frame sequence instead of the main one.
    virtual void AddFrameListener(IPhysicsFrameListener& listener, bool mt) = 0;
    virtual void RemoveFrameListener(IPhysicsFrameListener& listener) = 0;

    // Spatial database the physics objects register in (`STYPE_PHYSIC`).
    [[nodiscard]] virtual ISpatial_DB& SpatialSpace() = 0;

    // Game object lookups. `objects` is the list passed to IPhysics::CreateWorld(); all may
    // return nullptr.
    [[nodiscard]] virtual IGameObject* FindObject(CObjectList& objects, u16 id) = 0;
    [[nodiscard]] virtual IPhysicsShellHolder* AsShellHolder(IGameObject* object) = 0;
    [[nodiscard]] virtual IKinematics* ObjectKinematics(IGameObject* object) = 0;
};
} // namespace xray::physics
