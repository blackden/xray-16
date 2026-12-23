#include "stdafx.h"

#include "core/OsPaths.h"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>

#include <sys/stat.h>
#include <unistd.h>

#if defined(XR_PLATFORM_APPLE)
#include <mach-o/dyld.h> // _NSGetExecutablePath
#endif

namespace core
{
namespace
{
bool copy_out(const std::string& value, pstr out, size_t out_size)
{
    if (!out || out_size == 0)
        return false;
    if (value.size() + 1 > out_size)
    {
        out[0] = '\0';
        return false;
    }
    std::memcpy(out, value.c_str(), value.size() + 1);
    return true;
}

// `mkdir -p` with mode 0700 for every missing component (as SDL_GetPrefPath did).
bool make_dirs(const std::string& dir)
{
    for (size_t pos = 1; pos <= dir.size(); ++pos)
    {
        if (pos != dir.size() && dir[pos] != '/')
            continue;
        const std::string part = dir.substr(0, pos);
        if (part.empty() || part.back() == '/')
            continue;
        if (mkdir(part.c_str(), 0700) != 0 && errno != EEXIST)
            return false;
    }
    return true;
}

std::string executable_path()
{
#if defined(XR_PLATFORM_APPLE)
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string raw(size, '\0');
    if (_NSGetExecutablePath(raw.data(), &size) != 0)
        return {};
    char* resolved = realpath(raw.c_str(), nullptr);
#else
    char* resolved = realpath("/proc/self/exe", nullptr);
#endif
    if (!resolved)
        return {};
    std::string result(resolved);
    std::free(resolved);
    return result;
}
} // namespace

bool GetExecutableDir(pstr out, size_t out_size)
{
    std::string path = executable_path();
    const size_t slash = path.rfind('/');
    if (path.empty() || slash == std::string::npos)
    {
        copy_out({}, out, out_size);
        return false;
    }
    path.resize(slash + 1);

#if defined(XR_PLATFORM_APPLE)
    // SDL_GetBasePath returned the bundle resource dir; keep that contract.
    constexpr std::string_view bundle_macos = ".app/Contents/MacOS/";
    if (path.size() >= bundle_macos.size() &&
        std::string_view(path).substr(path.size() - bundle_macos.size()) == bundle_macos)
    {
        path.resize(path.size() - std::string_view("MacOS/").size());
        path += "Resources/";
    }
#endif
    return copy_out(path, out, out_size);
}

bool GetUserPrefDir(pcstr org, pcstr app, pstr out, size_t out_size)
{
    if (!app || !app[0])
    {
        copy_out({}, out, out_size);
        return false;
    }

    std::string base;
    const pcstr home = std::getenv("HOME");
#if defined(XR_PLATFORM_APPLE)
    if (!home || !home[0])
    {
        copy_out({}, out, out_size);
        return false;
    }
    base = std::string(home) + "/Library/Application Support";
#else
    if (const pcstr xdg = std::getenv("XDG_DATA_HOME"); xdg && xdg[0] == '/')
        base = xdg;
    else if (home && home[0])
        base = std::string(home) + "/.local/share";
    else
    {
        copy_out({}, out, out_size);
        return false;
    }
#endif
    while (base.size() > 1 && base.back() == '/')
        base.pop_back();

    std::string dir = base + "/";
    if (org && org[0])
        dir += std::string(org) + "/";
    dir += std::string(app) + "/";

    if (!make_dirs(dir))
    {
        copy_out({}, out, out_size);
        return false;
    }
    return copy_out(dir, out, out_size);
}
} // namespace core
