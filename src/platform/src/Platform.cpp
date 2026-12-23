#include "core/xrCore.h"

#include "platform/Platform.hpp"
#include "null/NullPlatform.hpp"

#include <array>
#include <cstring>
#include <string_view>

namespace xray::platform
{
// Defined by the native backend translation unit (`macos/` or `linux/`).
std::unique_ptr<IPlatform> CreateNativePlatform();

namespace
{
#if defined(XR_PLATFORM_APPLE)
constexpr Backend native_backend = Backend::MacOS;
#else
constexpr Backend native_backend = Backend::Linux;
#endif

constexpr std::array<Backend, 2> available_backends = {native_backend, Backend::Null};

// Value of `-<key> <value>` in a command line (empty when absent).
std::string_view arg_value(std::string_view cmd, std::string_view key)
{
    for (size_t pos = cmd.find(key); pos != std::string_view::npos; pos = cmd.find(key, pos + 1))
    {
        const bool at_word_start = pos == 0 || cmd[pos - 1] == ' ';
        const size_t value_start = pos + key.size();
        if (!at_word_start || value_start >= cmd.size() || cmd[value_start] != ' ')
            continue;
        const size_t begin = cmd.find_first_not_of(' ', value_start);
        if (begin == std::string_view::npos)
            return {};
        const size_t end = cmd.find(' ', begin);
        return cmd.substr(begin, end == std::string_view::npos ? std::string_view::npos : end - begin);
    }
    return {};
}

bool has_flag(std::string_view cmd, std::string_view flag)
{
    for (size_t pos = cmd.find(flag); pos != std::string_view::npos; pos = cmd.find(flag, pos + 1))
    {
        const size_t end = pos + flag.size();
        if ((pos == 0 || cmd[pos - 1] == ' ') && (end == cmd.size() || cmd[end] == ' '))
            return true;
    }
    return false;
}
} // namespace

const char* IPlatform::GetBackendName() const
{
    return BackendName(GetBackend());
}

std::span<const Backend> AvailableBackends()
{
    return available_backends;
}

Backend DefaultBackend()
{
    return native_backend;
}

const char* BackendName(Backend backend)
{
    switch (backend)
    {
    case Backend::MacOS:
        return "macos";
    case Backend::Linux:
        return "linux";
    case Backend::Null:
        return "null";
    }
    return "unknown";
}

bool ParseBackend(const char* name, Backend& out)
{
    if (!name)
        return false;
    for (const Backend backend : available_backends)
    {
        if (std::strcmp(name, BackendName(backend)) == 0)
        {
            out = backend;
            return true;
        }
    }
    return false;
}

Backend SelectBackend(const char* command_line)
{
    const std::string_view cmd = command_line ? command_line : "";
    const std::string_view requested = arg_value(cmd, "-platform");
    if (!requested.empty())
    {
        const std::string name(requested);
        Backend backend;
        if (ParseBackend(name.c_str(), backend))
            return backend;
        Msg("! platform: unknown backend '%s', using '%s'", name.c_str(), BackendName(native_backend));
    }
    if (has_flag(cmd, "-headless") || has_flag(cmd, "-dedicated"))
        return Backend::Null;
    return native_backend;
}

std::unique_ptr<IPlatform> CreatePlatform(Backend backend)
{
    if (backend == Backend::Null)
        return std::make_unique<null::NullPlatform>();
    if (backend == native_backend)
        return CreateNativePlatform();
    return nullptr;
}
} // namespace xray::platform
