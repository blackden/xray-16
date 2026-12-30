#pragma once

// Self-contained: XR_PLATFORM_*/XR_ARCHITECTURE_*, BOOL, DEBUG/MIXED mapping.
#include "Common/Platform.hpp"

#define MACRO_TO_STRING_HELPER(a) #a
#define MACRO_TO_STRING(a) MACRO_TO_STRING_HELPER(a)

#define CONCATENIZE_HELPER(a, b) a##b
#define CONCATENIZE(a, b) CONCATENIZE_HELPER(a, b)

// Warnings
#pragma warning(disable : 4127) // conditional expression is constant
#pragma warning(disable : 4345)

#ifdef XR_ARCHITECTURE_X64
#pragma warning(disable : 4512)
#endif

#pragma warning(disable : 4714) // __forceinline not inlined

#ifndef DEBUG
#pragma warning(disable : 4189) // local variable is initialized but not referenced
#endif                          // frequently in release code due to large amount of VERIFY

// Our headers
#include <tracy/Tracy.hpp>

#include "core/xrDebug.h"
// #include "vector.h"

#include "core/clsid.h"
// #include "Threading/Lock.hpp"
#include "core/xrMemory.h"

// #include "_stl_extensions.h"
#include "core/_std_extensions.h"
#include "math/_rect.h"
#include "math/_matrix.h"
#include "xrCommon/xr_vector.h"
#include "xrCommon/xr_set.h"
#include "core/xrsharedmem.h"
#include "core/xrstring.h"
#include "core/xr_resource.h"
#include "core/Compression/rt_compressor.h"
#include "core/xr_shared.h"
#include "core/string_concatenations.h"
#include "core/_flags.h"

// stl ext
struct xr_rtoken
{
    shared_str name;
    int id;

    xr_rtoken(pcstr _nm, int _id) : name(_nm), id(_id) {}

    void rename(pcstr _nm) { name = _nm; }
    bool equal(pcstr _nm) const { return (0 == xr_strcmp(name.c_str(), _nm)); }
};

#include "core/xr_shortcut.h"

#include "core/FS.h"
#include "core/log.h"
#include "core/xr_trims.h"
// L0 split (M2.2 #24): LocatorAPI.h / FileSystem.h / xr_ini.h live in `vfs`; include "vfs/vfs.h".
// Core-level headers they used to pull in transitively stay available here.
#include "Common/Noncopyable.hpp"
#include "xrCommon/xr_map.h"
#include "xrCommon/xr_smart_pointers.h"
#include "xrCommon/predicates.h"
#include "core/VfsHooks.h"
#include "core/FTimer.h"
#include "core/fastdelegate.h"

#include "core/net_utils.h"
#include "core/Threading/ThreadUtil.h"

// destructor
template <class T> class destructor
{
    T* ptr;

public:
    destructor(T* p) { ptr = p; }
    ~destructor() { xr_delete(ptr); }
    T& operator()() { return *ptr; }
};

// ***** The Core definition *****
class xrCore
{
    u32 buildId{0};
    static const pcstr buildDate;
    static const pcstr buildCommit;
    static const pcstr buildBranch;

public:
    xrCore();

    string64 ApplicationName;
    string64 ApplicationTitle;
    string_path ApplicationPath;
    string_path WorkingPath;
    string64 UserName;
    string64 CompName;
    char* Params;
    u32 dwFrame;
    bool PluginMode;

    void Initialize(pcstr ApplicationName, pcstr commandLine = nullptr, bool init_fs = true, pcstr fs_fname = nullptr,
                    bool plugin = false);
    void _destroy();

    u32 GetBuildId() const { return buildId; }
    static pcstr GetBuildDate() { return buildDate; }
    static pcstr GetBuildCommit() { return buildCommit; }
    static pcstr GetBuildBranch() { return buildBranch; }
    static pcstr SelectPosixLoginName(pcstr pw_name, pcstr pw_gecos, pcstr env_user = nullptr,
                                      pcstr env_logname = nullptr) noexcept;

private:
    void CalculateBuildId();
    void PrintBuildInfo();
};

extern xrCore Core;
