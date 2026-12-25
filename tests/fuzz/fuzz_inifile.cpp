#include "fuzz_harnesses.hpp"

#include "core/xrCore.h"
#include "core/FS.h"
#include "vfs/xr_ini.h"

#include <cstdlib>

namespace xray::fuzz
{
namespace
{
bool DenyInclude(pcstr)
{
    return false;
}
} // namespace

void InitCoreOnce()
{
    static bool initialized = false;
    if (!initialized)
    {
        initialized = true;
        Core.Initialize("fuzz", nullptr, false);
        std::atexit([] { Core._destroy(); });
    }
}

int RunIniFile(const uint8_t* data, size_t size)
{
    if (!data && size > 0)
        return 0;

    static size_t iterations = 0;

    CInifile::allow_include_func_t allow_include;
    allow_include.bind(&DenyInclude);

    IReader reader(const_cast<uint8_t*>(data), size);
    CInifile ini;
    if (CInifile::TryParse(&reader, ini, allow_include))
    {
        for (const CInifile::Sect* sect : ini.sections())
        {
            if (sect && sect->Name.c_str() && sect->Name.size() < 256)
            {
                (void)ini.section_exist(sect->Name.c_str());
                (void)ini.line_count(sect->Name.c_str());
            }
        }
    }

    if ((++iterations & 1023u) == 0u)
        Memory.mem_compact();

    return 0;
}
} // namespace xray::fuzz

#ifndef XRAY_CORPUS_REPLAY
extern "C" int LLVMFuzzerInitialize(int*, char***)
{
    xray::fuzz::InitCoreOnce();
    return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    return xray::fuzz::RunIniFile(data, size);
}
#endif
