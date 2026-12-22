#include "stdafx.h"

#include "vfs/ConfigSave.hpp"

#include <cctype>
#include <cstdio>
#include <cstring>
#include <string>

#if defined(XR_PLATFORM_POSIX)
#include <unistd.h>
#endif

namespace xray::vfs
{
namespace
{
bool is_space(char c)
{
    return std::isspace(static_cast<unsigned char>(c)) != 0;
}

// [begin, end) of `s` without leading/trailing whitespace.
void trim_bounds(pcstr s, size_t& begin, size_t& end)
{
    begin = 0;
    end = s ? std::strlen(s) : 0;
    while (begin < end && is_space(s[begin]))
        ++begin;
    while (end > begin && is_space(s[end - 1]))
        --end;
}
} // namespace

bool ResolveConfigSavePath(pcstr args, pcstr defaultConfigFile, string_path& outRelOrAbsName)
{
    outRelOrAbsName[0] = 0;

    size_t begin, end;
    pcstr src = args;
    trim_bounds(src, begin, end);
    if (begin == end)
    {
        src = defaultConfigFile;
        trim_bounds(src, begin, end);
        if (begin == end)
            return false;
    }

    std::string name(src + begin, end - begin);

    // Strip the extension of the file name only (a '.' in a directory name is not an extension).
    const size_t last_sep = name.find_last_of("/\\");
    const size_t name_start = last_sep == std::string::npos ? 0 : last_sep + 1;
    const size_t dot = name.rfind('.');
    if (dot != std::string::npos && dot >= name_start)
        name.resize(dot);

    // Nothing left of the file name: "", ".ltx", "dir/", "dir/.ltx".
    if (name.size() <= name_start)
        return false;

    name += ".ltx";
    if (name.size() >= sizeof(string_path))
        return false;

    std::memcpy(outRelOrAbsName, name.c_str(), name.size() + 1);
    return true;
}

bool AtomicWriteFile(pcstr targetPath, const void* data, size_t size)
{
    if (!targetPath || !targetPath[0] || (size != 0 && !data))
        return false;

    const std::string tmp_path = std::string(targetPath) + ".tmp";
    std::FILE* f = std::fopen(tmp_path.c_str(), "wb");
    if (!f)
        return false;

    bool ok = size == 0 || std::fwrite(data, 1, size, f) == size;
    ok = (std::fflush(f) == 0) && ok;
#if defined(XR_PLATFORM_POSIX)
    ok = ok && (::fsync(::fileno(f)) == 0);
#endif
    ok = (std::fclose(f) == 0) && ok;

    if (ok)
        ok = std::rename(tmp_path.c_str(), targetPath) == 0;

    if (!ok)
        std::remove(tmp_path.c_str());
    return ok;
}
} // namespace xray::vfs
