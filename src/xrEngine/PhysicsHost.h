#pragma once

// L3 `engine` (M3.5 #37): installs the engine-side services of the L2 `physics` module
// (IPhysicsWorldHost over CRenderDevice / IGame_Persistent / CObjectList, and
// IPhysicsSkeletonAdapter over the render module's IKinematics) and publishes the service in
// EngineContext::physics. CEngine::Initialize() installs, CEngine::Destroy() removes.

namespace xray::engine
{
struct EngineContext;

void InstallPhysicsHost(EngineContext& context);
void RemovePhysicsHost(EngineContext& context);
} // namespace xray::engine
