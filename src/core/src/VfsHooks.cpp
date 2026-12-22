#include "stdafx.h"

#include "core/VfsHooks.h"
#include "VfsAccess.h"

namespace core
{
namespace
{
VfsHooks g_vfs_hooks{};
} // namespace

void SetVfsHooks(const VfsHooks& hooks)
{
    g_vfs_hooks = hooks;
}
const VfsHooks& GetVfsHooks()
{
    return g_vfs_hooks;
}

namespace vfs_access
{
namespace
{
template <typename Fn> Fn checked(Fn fn, pcstr name)
{
    R_ASSERT3(fn, "core: VFS hook is not registered, call xray::vfs::RegisterCoreHooks():", name);
    return fn;
}
} // namespace

#define XR_VFS_HOOK(name) checked(g_vfs_hooks.name, #name)

IReader* r_open(pcstr alias, pcstr name)
{
    return XR_VFS_HOOK(r_open)(alias, name);
}
void r_close(IReader*& reader)
{
    XR_VFS_HOOK(r_close)(reader);
}

IWriter* w_open(pcstr alias, pcstr name)
{
    return XR_VFS_HOOK(w_open)(alias, name);
}
void w_close(IWriter*& writer)
{
    XR_VFS_HOOK(w_close)(writer);
}

bool exist(string_path* full_path, pcstr alias, pcstr name)
{
    return XR_VFS_HOOK(exist)(full_path, alias, name);
}

pcstr update_path(string_path& dest, pcstr alias, pcstr src, bool crash_on_not_found)
{
    return XR_VFS_HOOK(update_path)(dest, alias, src, crash_on_not_found);
}

void file_rename(pcstr src, pcstr dest, bool overwrite)
{
    XR_VFS_HOOK(file_rename)(src, dest, overwrite);
}

#undef XR_VFS_HOOK
} // namespace vfs_access
} // namespace core
