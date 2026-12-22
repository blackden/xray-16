#pragma once

// Private to `core`: checked wrappers over `core::VfsHooks` (see core/VfsHooks.h).
// A missing hook is a wiring bug (`xray::vfs::RegisterCoreHooks()` not called), so it asserts.

#include "core/VfsHooks.h"

namespace core::vfs_access
{
IReader* r_open(pcstr alias, pcstr name);
inline IReader* r_open(pcstr name)
{
    return r_open(nullptr, name);
}
void r_close(IReader*& reader);

IWriter* w_open(pcstr alias, pcstr name);
inline IWriter* w_open(pcstr name)
{
    return w_open(nullptr, name);
}
void w_close(IWriter*& writer);

bool exist(string_path* full_path, pcstr alias, pcstr name);
inline bool exist(pcstr name)
{
    return exist(nullptr, nullptr, name);
}

pcstr update_path(string_path& dest, pcstr alias, pcstr src, bool crash_on_not_found = true);
void file_rename(pcstr src, pcstr dest, bool overwrite);
} // namespace core::vfs_access
