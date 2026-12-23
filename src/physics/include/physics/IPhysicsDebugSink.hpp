#pragma once

// L2 `physics` (M3.5 #37): debug drawing / statistics sink of the physics world (DEBUG builds).
//
// The contract is the legacy `IDebugOutput` (`xrPhysics/debug_output.h`): physics draws contacts,
// AABBs and tries through it and never touches the renderer. L4 implements it
// (`src/xrGame/PHDebug.cpp`, CPHDebugOutput registers itself); until then a no-op sink is active.

#include "xrPhysics/debug_output.h"

#ifdef DEBUG
namespace xray::physics
{
using IPhysicsDebugSink = IDebugOutput;

// nullptr restores the built-in no-op sink.
void SetDebugSink(IPhysicsDebugSink* sink) noexcept;
[[nodiscard]] IPhysicsDebugSink& DebugSink() noexcept;
} // namespace xray::physics
#endif
