#pragma once

// Private precompiled header of L2 `physics`: L0 only (no xrEngine / xrSound / xrServerEntities).

#include "Common/Common.hpp"

#include "xrCore/xrCore.h"
#include "vfs/vfs.h" // M2.2 #24: no longer pulled in by xrCore.h

#include "cdb/xrCDB.h"
#include "materials/GameMtlLib.h"
#include "xrCore/_std_extensions.h"

#include "xrPhysics.h"
