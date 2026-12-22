#include "stdafx.h"
#include "core/Threading/ThreadUtil.h"

#if defined(XR_PLATFORM_POSIX)
#include <pthread.h>

#if defined(XR_PLATFORM_APPLE)
static int pthread_setname_np(pthread_t /*threadId*/, const char* name)
{
    return pthread_setname_np(name);
}
#endif
#endif

namespace Threading
{
#if defined(XR_PLATFORM_POSIX)
void SetCurrentThreadName(cpcstr name)
{
    if (auto error = pthread_setname_np(pthread_self(), name) != 0)
    {
        Msg("SetCurrentThreadName: failed to set thread name to '%s'. Errno: '%d'", name, error);
    }
#ifdef TRACY_ENABLE
    tracy::SetThreadName(name);
#endif
}

priority_level GetCurrentThreadPriorityLevel()
{
    return priority_level::normal;
}

priority_class GetCurrentProcessPriorityClass()
{
    return priority_class::normal;
}

void SetCurrentThreadPriorityLevel(priority_level prio) {}

void SetCurrentProcessPriorityClass(priority_class cls) {}
#else
void SetCurrentThreadName(cpcstr name) {}

priority_level GetCurrentThreadPriorityLevel()
{
    return priority_level::normal;
}
priority_class GetCurrentProcessPriorityClass()
{
    return priority_class::normal;
}

void SetCurrentThreadPriorityLevel(priority_level prio) {}
void SetCurrentProcessPriorityClass(priority_class cls) {}
#endif
} // namespace Threading
