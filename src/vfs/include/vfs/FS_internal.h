#ifndef FS_internalH
#define FS_internalH
#pragma once

#include "core/FS.h"
#include "core/lzhuf.h"
#include "vfs/PathEncoding.hpp"
#include <fcntl.h>

void VerifyPath(pcstr path);

// #define FS_DEBUG

#ifdef FS_DEBUG
extern u32 g_file_mapped_memory;
extern u32 g_file_mapped_count;
void dump_file_mappings();
extern void register_file_mapping(void* address, const u32& size, pcstr file_name);
extern void unregister_file_mapping(void* address, const u32& size);
#endif // DEBUG

void* FileDownload(pcstr fn, size_t* pdwSize = nullptr);
void FileCompress(pcstr fn, pcstr sign, void* data, size_t size);
void* FileDecompress(pcstr fn, pcstr sign, size_t* size = nullptr);

class CFileWriter final : public IWriter
{
private:
    FILE* hf;

public:
    CFileWriter(const char* name, bool exclusive)
    {
        R_ASSERT(name && name[0]);
        fName = name;
        VerifyPath(fName.c_str());
        const xr_string os_fn = xray::vfs::ToPosixPath(name);
        if (exclusive)
        {
#if defined(XR_PLATFORM_POSIX)
            // `_sopen` is plain open() here: SH_DENYWR (0) would land in the `mode` argument and
            // create the file as ---------- (unreadable by its owner). Same 0666 & ~umask as fopen().
            const int handle = ::open(os_fn.c_str(), O_WRONLY | O_TRUNC | O_CREAT, 0666);
#else
            const int handle = _sopen(os_fn.c_str(), _O_WRONLY | _O_TRUNC | _O_CREAT | _O_BINARY, SH_DENYWR);
#endif
#ifndef MASTER_GOLD
            if (handle == -1)
            {
                string1024 error;
                xr_strerror(errno, error, sizeof(error));
                Msg("! Can't create file: '%s'. Error: '%s'.", os_fn.c_str(), error);
            }
#endif
            hf = handle != -1 ? _fdopen(handle, "wb") : nullptr;
        }
        else
        {
            hf = fopen(os_fn.c_str(), "wb");
            if (hf == 0)
            {
                string1024 error;
                xr_strerror(errno, error, sizeof(error));
                Msg("! Can't write file: '%s'. Error: '%s'.", os_fn.c_str(), error);
            }
        }
    }

    ~CFileWriter() override
    {
        if (0 != hf)
        {
            fclose(hf);
            // release RO attrib
        }
    }
    // kernel
    void w(const void* _ptr, size_t count) override
    {
        if ((0 != hf) && (0 != count))
        {
            const size_t mb_sz = 0x1000000; // 2 MB
            u8* ptr = (u8*)_ptr;
            size_t req_size;
            for (req_size = count; req_size > mb_sz; req_size -= mb_sz, ptr += mb_sz)
            {
                size_t W = fwrite(ptr, mb_sz, 1, hf);
                string1024 error;
                xr_strerror(errno, error, sizeof(error));
                R_ASSERT3(W == 1, "Can't write mem block to file. Disk maybe full.", error);
            }
            if (req_size)
            {
                size_t W = fwrite(ptr, req_size, 1, hf);
                string1024 error;
                xr_strerror(errno, error, sizeof(error));
                R_ASSERT3(W == 1, "Can't write mem block to file. Disk maybe full.", error);
            }
        }
    };

    void seek(size_t pos) override
    {
        if (0 != hf)
            fseek(hf, pos, SEEK_SET);
    };
    size_t tell() override { return (0 != hf) ? ftell(hf) : 0; };
    bool valid() override { return (0 != hf); }

    void flush() override
    {
        if (hf)
            fflush(hf);
    };
};

class CPackReader final : public IReader
{
    void* base_address;

public:
    CPackReader(void* _base, void* _data, size_t _size) : IReader(_data, _size), base_address(_base) {}
    ~CPackReader() override;
};
class CFileReader final : public IReader
{
public:
    CFileReader(pcstr name);
    ~CFileReader() override;
};
class CCompressedReader final : public IReader
{
public:
    CCompressedReader(const char* name, const char* sign);
    ~CCompressedReader() override;
};
class CVirtualFileReader final : public IReader
{
private:
#if defined(XR_PLATFORM_POSIX)
    int hSrcFile;
#else
#error Select or add implementation for your platform
#endif

public:
    CVirtualFileReader(pcstr cFileName);
    ~CVirtualFileReader() override;
};

class CVirtualFileRW final : public IReader
{
private:
#if defined(XR_PLATFORM_POSIX)
    int hSrcFile;
#else
#error Select or add implementation for your platform
#endif

public:
    CVirtualFileRW(pcstr cFileName);
    ~CVirtualFileRW() override;
};

#endif
