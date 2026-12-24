#pragma once

#include <cstdio>
#include <sys/stat.h>
#include <utime.h>

#include "core/xr_types.h"
#include "xrCommon/xr_string.h"

namespace xray::vfs
{
// Registers (vfsPath, osUtf8Path) as an OS root prefix when ToPosixPath(vfsPath) differs
// from osUtf8Path (comparing with '/' separators and without trailing '/').
void MaybeRegisterOsRootPrefix(const xr_string& vfsPath, const xr_string& osUtf8Path);

// Resolves `vfsPath` in order:
//  (a) CLocatorAPI::m_disk_path_overrides hit (when xr_FS is initialized),
//  (b) ToPosixPath(vfsPath) (NFC UTF-8),
//  (c) on ENOENT: ToPosixNfdPath(vfsPath) (if distinct), then raw '/'-separated vfsPath.
int PosixStat(pcstr vfsPath, struct stat* st);
int PosixOpenRead(pcstr vfsPath);
int PosixOpenReadWriteCreate(pcstr vfsPath, mode_t mode);
FILE* PosixFopenModify(pcstr vfsPath);
int PosixUnlink(pcstr vfsPath);
int PosixRmdir(pcstr vfsPath);
int PosixRename(pcstr srcVfsPath, pcstr destVfsPath);
int PosixUtime(pcstr vfsPath, const struct utimbuf* times);

// Opens an OS-originated UTF-8 path directly (normalizing '\' -> '/' only, never calling ToPosixPath).
int OpenOsPath(pcstr osUtf8Path);
bool OpenOsFileHandle(pcstr osUtf8Path, size_t& size, int& file_handle);
} // namespace xray::vfs
