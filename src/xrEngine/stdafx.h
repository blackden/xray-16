#pragma once

#include "Common/Common.hpp"

#ifdef _EDITOR
#include "editors/ECore/stdafx.h"
#else

#if 1 // ndef NDEBUG
#ifndef INGAME_EDITOR
#define INGAME_EDITOR
#endif // #ifndef INGAME_EDITOR
#endif // #ifndef NDEBUG

#include "xrCore/xrCore.h"
#include "vfs/vfs.h"             // M2.2 #24: no longer pulled in by xrCore.h
#include "Include/xrAPI/xrAPI.h" // M2.2 #24: no longer pulled in by Common.hpp
#include "xrCore/_std_extensions.h"

// Our headers
#include "Engine.h"
#include "defines.h"
#ifndef NO_XRLOG
#include "xrCore/log.h"
#endif
#include "device.h"
#include "xrCore/FS.h"

#include "cdb/xrXRC.h"

#include "xrSound/Sound.h"

extern CInifile* pGameIni;

#endif // _EDITOR
