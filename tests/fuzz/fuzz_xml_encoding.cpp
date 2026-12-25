#include "fuzz_harnesses.hpp"

#include "core/xrCore.h"
#include "core/Text/StringConversion.hpp"
#include "vfs/XML/XMLDocument.hpp"

#include <cstdlib>
#include <string>

namespace xray::fuzz
{
int RunXmlEncoding(const uint8_t* data, size_t size)
{
    if (!data && size > 0)
        return 0;

    std::string input(reinterpret_cast<const char*>(data), size);

    XMLDocument doc;
    if (doc.Set(input.c_str(), /*fatal=*/false))
    {
        (void)doc.IsUtf8();
        (void)doc.IsErrored();
        if (doc.GetRoot())
        {
            pcstr raw = doc.Read(doc.GetRoot(), "string:text", 0, nullptr);
            if (raw)
            {
                const xr_string decoded = StringFromUTF8(raw, Cp1251Locale());
                (void)decoded.size();
            }
            pcstr alt = doc.Read(doc.GetRoot(), "t", 0, nullptr);
            if (alt)
            {
                const xr_string decoded = StringFromUTF8(alt, Cp1251Locale());
                (void)decoded.size();
            }
        }
    }

    const xr_string direct = StringFromUTF8(input.c_str(), Cp1251Locale());
    (void)direct.size();
    return 0;
}
} // namespace xray::fuzz

#ifndef XRAY_CORPUS_REPLAY
extern "C" int LLVMFuzzerInitialize(int*, char***)
{
    static bool initialized = false;
    if (!initialized)
    {
        initialized = true;
        Core.Initialize("fuzz_xml", nullptr, false);
        std::atexit([] { Core._destroy(); });
    }
    return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    return xray::fuzz::RunXmlEncoding(data, size);
}
#endif
