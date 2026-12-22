#pragma once

// L0 `vfs` (#47): `cfg_save` helpers. Plain C stdio/POSIX, no CLocatorAPI, so unit-testable.

#include <cstddef>

#include "core/xr_types.h"

namespace xray::vfs
{
// Name for `cfg_save [name]`: trims whitespace from `args`, falls back to `defaultConfigFile`
// when `args` is empty, replaces the extension of the last path component with `.ltx`.
// Returns false (and leaves `out` empty) for an empty / whitespace-only / extension-only name
// or one that does not fit `string_path`, so a bare ".ltx" is never produced. Also returns false
// when any '/'- or '\\'-separated component is "..", so the name cannot escape its base directory.
bool ResolveConfigSavePath(pcstr args, pcstr defaultConfigFile, string_path& outRelOrAbsName);

// Writes `size` bytes to `<targetPath>.tmp`, flushes + fsyncs, closes, then rename()s it over
// `targetPath` (atomic on POSIX within one file system). On any failure the `.tmp` is removed and
// `targetPath` is left untouched. `targetPath` uses the OS separator ('/').
bool AtomicWriteFile(pcstr targetPath, const void* data, size_t size);
} // namespace xray::vfs
