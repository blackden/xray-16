#pragma once

// L0 `core` -> `vfs` inversion point (M2.2 #24).
// `core` never names CLocatorAPI / EFS_Utils / CInifile. Code inside `core` that needs files
// (logs, post-process, motions, lzo dictionary, DSA dumps) goes through these callbacks.
// `vfs` fills them in `xray::vfs::RegisterCoreHooks()`; the application calls it before
// `Core.Initialize(...)`. Every pointer defaults to `nullptr` (= no file system registered).

#include "core/xr_types.h"
#include "xrCommon/xr_string.h"

class IReader;
class IWriter;

namespace core
{
struct VfsHooks
{
    // Open `name` under path alias `alias` (`nullptr` = `name` is a full/virtual path).
    // Returns `nullptr` when the file is missing.
    IReader* (*r_open)(pcstr alias, pcstr name) = nullptr;
    void (*r_close)(IReader*& reader) = nullptr;

    IWriter* (*w_open)(pcstr alias, pcstr name) = nullptr;
    void (*w_close)(IWriter*& writer) = nullptr;

    // `full_path` (optional) receives the resolved path, like `CLocatorAPI::exist(fn, path, name)`.
    bool (*exist)(string_path* full_path, pcstr alias, pcstr name) = nullptr;

    // Resolve `src` under alias `alias` into `dest`. Returns `nullptr` if the alias is unknown
    // and `crash_on_not_found` is false.
    pcstr (*update_path)(string_path& dest, pcstr alias, pcstr src, bool crash_on_not_found) = nullptr;

    void (*file_rename)(pcstr src, pcstr dest, bool overwrite) = nullptr;

    // Convert between VFS internal CP1251 (`\`) and OS UTF-8 (`/`), honoring registered OS root prefixes.
    xr_string (*to_posix_path)(pcstr vfs_path) = nullptr;
    xr_string (*from_posix_path)(pcstr os_path) = nullptr;

    // Called by `xrCore::Initialize`: creates the VFS objects on first use and mounts them
    // (reads `fsgame.ltx`) when `mount` is true.
    void (*init_fs)(pcstr fs_fname, bool mount) = nullptr;
    // Called by `xrCore::_destroy` on the last reference.
    void (*destroy_fs)() = nullptr;
};

void SetVfsHooks(const VfsHooks& hooks);
const VfsHooks& GetVfsHooks();
} // namespace core
