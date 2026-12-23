#pragma once

// L2 `devtools` (M3.6 #38): fork version string for the main menu corner and logs (#183).
// `XRAY_FORK_VERSION` (root CMake cache) + git sha7 (`xrCore::GetBuildCommit`) + build id.

#include <cstdint>
#include <string>
#include <string_view>

namespace xray::devtools
{
// XRAY_FORK_VERSION, e.g. "1.6.02.dev".
const char* GetForkVersion() noexcept;

// "<version> (<sha7>, build <id>)"; the sha part is dropped when `commit` is empty or not hex,
// the build part when `build_id` is 0: "1.6.02.dev (build 912)", "1.6.02.dev (a871103)".
std::string FormatBuildVersion(std::string_view version, std::string_view commit, std::uint32_t build_id);

// FormatBuildVersion(GetForkVersion(), xrCore::GetBuildCommit(), Core.GetBuildId()).
std::string GetBuildVersionString();
} // namespace xray::devtools
