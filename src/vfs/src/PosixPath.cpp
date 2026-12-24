#include "stdafx.h"
#pragma hdrstop

#include "PosixPath.hpp"

#include "vfs/LocatorAPI.h"
#include "vfs/PathEncoding.hpp"

#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>

namespace xray::vfs
{
namespace
{
xr_string NormalizeForCompare(std::string_view p)
{
    xr_string out(p.data(), p.size());
    std::replace(out.begin(), out.end(), '\\', '/');
    while (out.size() > 1 && out.back() == '/')
        out.pop_back();
    return out;
}

template <typename Result, typename Fn, typename IsOk>
Result ResolveAndTry(pcstr vfsPath, Result invalidResult, IsOk isOk, Fn&& fn)
{
    if (!vfsPath || !vfsPath[0])
    {
        errno = ENOENT;
        return invalidResult;
    }

    int last_errno = 0;

    if (xr_FS)
    {
        xr_string override_path;
        if (xr_FS->FindDiskPathOverride(vfsPath, override_path))
        {
            errno = 0;
            const Result r = fn(override_path.c_str());
            if (isOk(r))
                return r;
            last_errno = errno;
            if (last_errno != ENOENT)
                return r;
        }
    }

    const xr_string nfc = ToPosixPath(vfsPath);
    errno = 0;
    {
        const Result r = fn(nfc.c_str());
        if (isOk(r))
            return r;
        last_errno = errno;
        if (last_errno != ENOENT)
            return r;
    }

    const xr_string nfd = ToPosixNfdPath(vfsPath);
    if (nfd != nfc)
    {
        errno = 0;
        const Result r = fn(nfd.c_str());
        if (isOk(r))
            return r;
        last_errno = errno;
        if (last_errno != ENOENT)
            return r;
    }

    xr_string raw(vfsPath);
    std::replace(raw.begin(), raw.end(), '\\', '/');
    if (raw != nfc && raw != nfd)
    {
        errno = 0;
        const Result r = fn(raw.c_str());
        if (isOk(r))
            return r;
        return r;
    }

    errno = last_errno ? last_errno : ENOENT;
    return invalidResult;
}
} // namespace

void MaybeRegisterOsRootPrefix(const xr_string& vfsPath, const xr_string& osUtf8Path)
{
    if (vfsPath.empty() || osUtf8Path.empty())
        return;
    const xr_string roundtrip = NormalizeForCompare(ToPosixPath(vfsPath.c_str()));
    const xr_string expected = NormalizeForCompare(osUtf8Path);
    if (roundtrip != expected)
        RegisterOsRootPrefix(vfsPath, osUtf8Path);
}

int PosixStat(pcstr vfsPath, struct stat* st)
{
    return ResolveAndTry(
        vfsPath, -1, [](int r) { return r == 0; }, [st](pcstr os_path) { return ::stat(os_path, st); });
}

int PosixOpenRead(pcstr vfsPath)
{
    return ResolveAndTry(
        vfsPath, -1, [](int fd) { return fd != -1; }, [](pcstr os_path) { return ::open(os_path, O_RDONLY); });
}

int PosixOpenReadWriteCreate(pcstr vfsPath, mode_t mode)
{
    const int existing = ResolveAndTry(
        vfsPath, -1, [](int fd) { return fd != -1; }, [](pcstr os_path) { return ::open(os_path, O_RDWR); });
    if (existing != -1 || errno != ENOENT)
        return existing;

    const xr_string nfc = ToPosixPath(vfsPath);
    if (nfc.empty())
    {
        errno = ENOENT;
        return -1;
    }
    return ::open(nfc.c_str(), O_RDWR | O_CREAT, mode);
}

FILE* PosixFopenModify(pcstr vfsPath)
{
    return ResolveAndTry(
        vfsPath, static_cast<FILE*>(nullptr), [](FILE* f) { return f != nullptr; },
        [](pcstr os_path) { return std::fopen(os_path, "r+b"); });
}

int PosixUnlink(pcstr vfsPath)
{
    return ResolveAndTry(vfsPath, -1, [](int r) { return r == 0; }, [](pcstr os_path) { return ::unlink(os_path); });
}

int PosixRmdir(pcstr vfsPath)
{
    return ResolveAndTry(vfsPath, -1, [](int r) { return r == 0; }, [](pcstr os_path) { return ::rmdir(os_path); });
}

int PosixRename(pcstr srcVfsPath, pcstr destVfsPath)
{
    const xr_string os_dest = ToPosixPath(destVfsPath);
    if (os_dest.empty())
    {
        errno = ENOENT;
        return -1;
    }
    return ResolveAndTry(
        srcVfsPath, -1, [](int r) { return r == 0; },
        [&os_dest](pcstr os_src) { return ::rename(os_src, os_dest.c_str()); });
}

int PosixUtime(pcstr vfsPath, const struct utimbuf* times)
{
    return ResolveAndTry(
        vfsPath, -1, [](int r) { return r == 0; }, [times](pcstr os_path) { return ::utime(os_path, times); });
}

int OpenOsPath(pcstr osUtf8Path)
{
    if (!osUtf8Path || !osUtf8Path[0])
    {
        errno = ENOENT;
        return -1;
    }
    xr_string os_path(osUtf8Path);
    std::replace(os_path.begin(), os_path.end(), '\\', '/');
    return ::open(os_path.c_str(), O_RDONLY);
}

bool OpenOsFileHandle(pcstr osUtf8Path, size_t& size, int& file_handle)
{
    file_handle = OpenOsPath(osUtf8Path);
    if (file_handle == -1)
    {
        Sleep(1);
        file_handle = OpenOsPath(osUtf8Path);
        if (file_handle == -1)
            return false;
    }
    struct stat st{};
    if (::fstat(file_handle, &st) != 0)
    {
        ::close(file_handle);
        file_handle = -1;
        return false;
    }
    size = static_cast<size_t>(st.st_size);
    return true;
}
} // namespace xray::vfs
