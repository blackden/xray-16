#pragma once

// L1 `platform`: pure alert-message formatting helper (M4.2 #51). No SDL types,
// no state: unit-tested headlessly in `tests/platform/`.

#include <cstddef>
#include <string>
#include <string_view>

namespace xray::platform
{
// Truncates an assertion/error dialog message so NSAlert/SDL message boxes never
// grow off-screen. Returns `message` unchanged when it fits within both
// `maxLines` lines and `maxBytes` bytes; otherwise truncates at the earlier of
// the `maxLines`-th newline or `maxBytes` bytes (backing up to a UTF-8 codepoint
// boundary and trimming any trailing '\r') and appends
// "\n... (truncated; full trace in log)".
[[nodiscard]] std::string TruncateAlertMessage(std::string_view message, std::size_t maxLines = 16,
                                               std::size_t maxBytes = 1024);
} // namespace xray::platform
