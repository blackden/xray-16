#include "devtools/BuildInfo.hpp"

#include "core/xrCore.h"

#include <algorithm>

#ifndef XRAY_FORK_VERSION
#error XRAY_FORK_VERSION must come from the root CMake cache (src/devtools/CMakeLists.txt)
#endif

namespace xray::devtools
{
namespace
{
bool is_hex(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}
} // namespace

const char* GetForkVersion() noexcept
{
    return XRAY_FORK_VERSION;
}

std::string FormatBuildVersion(std::string_view version, std::string_view commit, std::uint32_t build_id)
{
    constexpr std::size_t sha_length = 7;
    const bool has_sha = commit.size() >= sha_length && std::all_of(commit.begin(), commit.end(), is_hex);

    std::string out(version.empty() ? std::string_view("unknown") : version);
    if (!has_sha && build_id == 0)
        return out;
    out += " (";
    if (has_sha)
        out += commit.substr(0, sha_length);
    if (build_id != 0)
    {
        if (has_sha)
            out += ", ";
        out += "build ";
        out += std::to_string(build_id);
    }
    out += ')';
    return out;
}

std::string GetBuildVersionString()
{
    const char* commit = xrCore::GetBuildCommit();
    return FormatBuildVersion(GetForkVersion(), commit ? commit : "", Core.GetBuildId());
}
} // namespace xray::devtools
