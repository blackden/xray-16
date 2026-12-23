#pragma once

// L2 `physics` (M3.5 #37): the hit types physics produces. `ALife::EHitType` is defined by L4
// (`xrServerEntities/alife_space.h`); physics only forward-declares it and names the two values
// it raises. L4 checks the values against the full enum (static_assert in
// `src/xrGame/PhysicsScriptExport.cpp`).

#include "xrCore/xr_types.h"

namespace ALife
{
enum EHitType : u32;
} // namespace ALife

namespace xray::physics::hit_type
{
inline constexpr ALife::EHitType strike = static_cast<ALife::EHitType>(7);    // eHitTypeStrike
inline constexpr ALife::EHitType explosion = static_cast<ALife::EHitType>(8); // eHitTypeExplosion
} // namespace xray::physics::hit_type
