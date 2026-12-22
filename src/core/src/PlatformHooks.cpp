#include "stdafx.h"

#include "core/PlatformHooks.h"

namespace core
{
namespace
{
PlatformHooks g_platform_hooks{};
} // namespace

void SetPlatformHooks(const PlatformHooks& hooks)
{
    g_platform_hooks = hooks;
}

const PlatformHooks& GetPlatformHooks()
{
    return g_platform_hooks;
}

pcstr PlatformLastError()
{
    if (g_platform_hooks.last_error)
    {
        if (const pcstr error = g_platform_hooks.last_error())
            return error;
    }
    return "";
}
} // namespace core
