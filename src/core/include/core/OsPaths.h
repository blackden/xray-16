#pragma once

// Pure OS paths for L0 (M2.4 #26): no SDL, no window session needed.
// Both return directories with a trailing '/', like the former SDL_GetBasePath /
// SDL_GetPrefPath, and false (with `out` = "") on failure or when `out_size`
// is too small.

#include "core/xr_types.h"

namespace core
{
// Directory of the running executable (`/proc/self/exe` on Linux,
// `_NSGetExecutablePath` on macOS). On macOS a binary inside
// `X.app/Contents/MacOS/` reports `X.app/Contents/Resources/`, the same as
// SDL_GetBasePath for bundles (GameDataResolver handles both forms).
bool GetExecutableDir(pstr out, size_t out_size);

// Per-user writable data directory, created if missing:
// Linux `$XDG_DATA_HOME/<org>/<app>/` (default `~/.local/share/...`),
// macOS `~/Library/Application Support/<org>/<app>/`.
bool GetUserPrefDir(pcstr org, pcstr app, pstr out, size_t out_size);
} // namespace core
