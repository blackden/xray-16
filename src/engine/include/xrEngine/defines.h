#pragma once

#ifdef DEBUG
extern bool bDebug;
#else
#define bDebug 0
#endif

// textures
extern int psTextureLOD;

#include "Include/xrRender/DeviceFlags.h" // psDeviceFlags bits (L2 render contract, M3.4 #36)

extern DeviceMode psDeviceMode;
extern Flags32 psDeviceFlags;

class CInifile;
extern CInifile* pGameIni;

#include "Common/FSMacros.hpp"
