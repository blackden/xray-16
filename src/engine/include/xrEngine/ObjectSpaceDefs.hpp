#pragma once

// L3 `engine`: game object id types used by IGameObject (M3.7 #39).
//
// The full definitions stay in L4: `GameObject::ECallbackType` in `xrGame/game_object_space.h`
// and `ALife::_STORY_ID` in `xrServerEntities/alife_space.h`; both include this header. The
// opaque enum and the alias are ABI-identical to them, so the L4 overrides of
// IGameObject::callback() / story_id() keep their exact signatures.

#include "core/xr_types.h"

namespace GameObject
{
enum ECallbackType : u32; // enumerators: xrGame/game_object_space.h
} // namespace GameObject

namespace ALife
{
using _STORY_ID = u32; // Story ID
} // namespace ALife
