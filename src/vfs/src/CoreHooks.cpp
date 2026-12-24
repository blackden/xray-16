// Wires `core::VfsHooks` to CLocatorAPI / EFS_Utils (M2.2 #24).
#include "stdafx.h"
#pragma hdrstop

#include "core/VfsHooks.h"
#include "vfs/PathEncoding.hpp"
#include "PosixPath.hpp"

namespace xray::vfs
{
namespace
{
IReader* r_open(pcstr alias, pcstr name)
{
    return FS.r_open(alias, name);
}
void r_close(IReader*& reader)
{
    FS.r_close(reader);
}

IWriter* w_open(pcstr alias, pcstr name)
{
    return FS.w_open(alias, name);
}
void w_close(IWriter*& writer)
{
    FS.w_close(writer);
}

bool exist(string_path* full_path, pcstr alias, pcstr name)
{
    if (full_path)
        return FS.exist(*full_path, alias, name);
    if (alias)
        return FS.exist(alias, name);
    return FS.exist(name);
}

pcstr update_path(string_path& dest, pcstr alias, pcstr src, bool crash_on_not_found)
{
    return FS.update_path(dest, alias, src, crash_on_not_found);
}

void file_rename(pcstr src, pcstr dest, bool overwrite)
{
    FS.file_rename(src, dest, overwrite);
}

xr_string to_posix_path(pcstr vfs_path)
{
    return ToPosixPath(vfs_path);
}

xr_string from_posix_path(pcstr os_path)
{
    const xr_string vfs_path = FromPosixPath(os_path);
    if (os_path && os_path[0])
        MaybeRegisterOsRootPrefix(vfs_path, os_path);
    return vfs_path;
}

// Former body of xrCore::Initialize (before M2.2 #24).
void init_fs(pcstr fs_fname, bool mount)
{
    if (!xr_FS)
        xr_FS = xr_make_unique<CLocatorAPI>();
    if (!xr_EFS)
        xr_EFS = xr_make_unique<EFS_Utils>();

    if (!mount)
        return;

    cpcstr params = Core.Params;
    u32 flags = 0u;
    if (strstr(params, "-build") != nullptr)
        flags |= CLocatorAPI::flBuildCopy;
    if (strstr(params, "-ebuild") != nullptr)
        flags |= CLocatorAPI::flBuildCopy | CLocatorAPI::flEBuildCopy;
#ifdef DEBUG
    if (strstr(params, "-cache"))
        flags |= CLocatorAPI::flCacheFiles;
    else
        flags &= ~CLocatorAPI::flCacheFiles;
#endif // DEBUG

    // TODO Add proper check for CMake Windows build
    if (xr_stricmp(Core.ApplicationPath, CMAKE_INSTALL_FULL_DATAROOTDIR) != 0)
        flags |= CLocatorAPI::flScanAppRoot;

    if (strstr(params, "-file_activity") != nullptr)
        flags |= CLocatorAPI::flDumpFileActivity;

    FS._initialize(flags, nullptr, fs_fname);
    EFS._initialize();
}

void destroy_fs()
{
    if (xr_FS)
        FS._destroy();
    if (xr_EFS)
        EFS._destroy();
    xr_FS = nullptr;
    xr_EFS = nullptr;
}
} // namespace

void RegisterCoreHooks()
{
    ::core::VfsHooks hooks;
    hooks.r_open = &r_open;
    hooks.r_close = &r_close;
    hooks.w_open = &w_open;
    hooks.w_close = &w_close;
    hooks.exist = &exist;
    hooks.update_path = &update_path;
    hooks.file_rename = &file_rename;
    hooks.to_posix_path = &to_posix_path;
    hooks.from_posix_path = &from_posix_path;
    hooks.init_fs = &init_fs;
    hooks.destroy_fs = &destroy_fs;
    ::core::SetVfsHooks(hooks);
}
} // namespace xray::vfs
