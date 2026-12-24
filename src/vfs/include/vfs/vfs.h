#pragma once

// L0 `vfs` umbrella (M2.2 #24): virtual file system (CLocatorAPI `FS`, EFS_Utils `EFS`),
// LTX ini (CInifile), OS-backed streams and XML. Depends only on `core` + `math`.
#include "core/xrCore.h"
#include "vfs/xr_ini.h"
#include "vfs/LocatorAPI.h"
#include "vfs/FileSystem.h"
#include "vfs/FS_internal.h"
#include "vfs/GameDataResolver.hpp"
#include "vfs/ConfigSave.hpp"
#include "vfs/PathEncoding.hpp"

namespace xray::vfs
{
// Fill `core::VfsHooks` with CLocatorAPI-backed callbacks. Call once before
// `Core.Initialize(...)` so it can create/mount `FS` and `EFS`.
void RegisterCoreHooks();
} // namespace xray::vfs
