#pragma once

#include "Common/Common.hpp"
#include "xrCore/xrCore.h"
#include "vfs/vfs.h" // M2.2 #24: no longer pulled in by xrCore.h
// L4 legacy engine globals (GEnv, Device, Engine, ..., M3.7 #39): after the L0–L3 headers.
#include "xrServerEntities/legacy/EngineGlobals.hpp"
#include "AISpaceBase.hpp"
