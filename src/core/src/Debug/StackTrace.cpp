#include "stdafx.h"

#include "core/Debug/StackTrace.h"

#include "core/Threading/ScopeLock.hpp"

#if defined(XR_PLATFORM_LINUX) || defined(XR_PLATFORM_APPLE)
#if __has_include(<execinfo.h>)
#include <execinfo.h>
#define BACKTRACE_AVAILABLE

#if __has_include(<cxxabi.h>)
#include <cxxabi.h>
#include <dlfcn.h>
#define CXXABI_AVAILABLE
#endif
#endif
#endif

#if defined(BACKTRACE_AVAILABLE)
xr_vector<xr_string> BuildStackTrace(u16 maxFramesCount)
{
    xr_vector<xr_string> result;

    void** array = reinterpret_cast<void**>(xr_alloca(sizeof(void*) * maxFramesCount));
    int nptrs = backtrace(array, maxFramesCount); // get void*'s for all entries on the stack
    char** strings = backtrace_symbols(array, nptrs);

    if (strings)
    {
        size_t demangledBufSize = 0;
        char* demangledName = nullptr;
        for (int i = 1; i < nptrs; i++) // skip this function
        {
            char* functionName = strings[i];

#ifdef CXXABI_AVAILABLE
            Dl_info info;

            if (dladdr(array[i], &info))
            {
                if (info.dli_sname)
                {
                    int status = -1;
                    demangledName = abi::__cxa_demangle(info.dli_sname, demangledName, &demangledBufSize, &status);
                    if (status == 0)
                    {
                        functionName = demangledName;
                    }
                }
            }
#endif
            result.emplace_back(functionName);
        }
        ::free(demangledName);
        ::free(strings);
    }

    return result;
}
#else
xr_vector<xr_string> BuildStackTrace(u16 maxFramesCount)
{
#pragma todo("Implement stack trace for this platform")
    return {"Stack trace is not implemented for this platform."};
}
#endif
