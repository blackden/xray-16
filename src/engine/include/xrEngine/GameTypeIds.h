#pragma once

// L3 `engine`: game type ids (M3.7 #39). Moved from L4 `xrServerEntities/gametype_chooser.h`,
// which includes this header, so L3 (`IGame_Persistent::params`) does not include L4.

#include "core/xr_types.h"

enum EGameIDs
{
    eGameIDNoGame = u32(0),
    eGameIDSingle = u32(1) << 0,
    eGameIDDeathmatch = u32(1) << 1,
    eGameIDTeamDeathmatch = u32(1) << 2,
    eGameIDArtefactHunt = u32(1) << 3,
    eGameIDCaptureTheArtefact = u32(1) << 4,
    eGameIDDominationZone = u32(1) << 5,
    eGameIDTeamDominationZone = u32(1) << 6,
};
