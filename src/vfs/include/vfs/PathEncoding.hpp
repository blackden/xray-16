#pragma once

// L0 `vfs` (#41): locale-independent CP1251 <-> UTF-8 path encoding for POSIX/APFS.
// Zero std::locale, zero SDL, zero external dependencies.
//
// Invariant: VFS internal strings (`FS_Path`, `m_files`, `Core.UserName`, save/screenshot
// names) use CP1251 with `\` separators; OS-facing POSIX paths use UTF-8 with `/` separators.
// Non-CP1251 OS directory roots are registered explicitly via RegisterOsRootPrefix() rather
// than guessed heuristically per filename.

#include <string_view>

#include "core/xr_types.h"
#include "xrCommon/xr_string.h"

namespace xray::vfs
{
// Registers an OS-originated directory root whose UTF-8 path cannot round-trip cleanly through
// CP1251 (e.g. `/Users/田中/` or an NFD-normalized Linux root). Subsequent ToPosixPath /
// ToPosixNfdPath calls emit `osUtf8Prefix` verbatim and convert only the remainder.
void RegisterOsRootPrefix(std::string_view vfsPrefix, std::string_view osUtf8Prefix);
void ClearOsRootPrefixes();

// Unconditional CP1251 -> UTF-8 conversion (unassigned 0x98 maps to U+FFFD).
xr_string Cp1251ToUtf8(std::string_view cp1251);

// VFS CP1251 (`\`) -> OS UTF-8 (`/`), honoring registered OS root prefixes.
xr_string ToPosixPath(pcstr vfsPath);

// VFS CP1251 (`\`) -> NFD-decomposed OS UTF-8 (`/`), decomposing Й/й/Ё/ё/Ї/ї/Ѓ/ѓ/Ќ/ќ/Ў/ў
// on non-prefix segments for ENOENT disk fallback.
xr_string ToPosixNfdPath(pcstr vfsPath);

// OS UTF-8 (`/`) -> VFS CP1251 (`\`), component-by-component:
//  - folds macOS HFS+/APFS NFD sequences (Й/й/Ё/ё/Ї/ї/Ѓ/ѓ/Ќ/ќ/Ў/ў) before CP1251 lookup,
//  - preserves invalid UTF-8 components raw (legacy Linux CP1251 saves),
//  - preserves valid UTF-8 components containing non-CP1251 code points verbatim.
xr_string Utf8ToCp1251Path(std::string_view osUtf8);
xr_string FromPosixPath(pcstr osPath);
} // namespace xray::vfs
