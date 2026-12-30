// OS-backed streams split out of core/FS.cpp (M2.2 #24): file/pack/mmap readers, LZ file
// (de)compression and directory creation. Pure in-memory streams stay in `core`.
#include "stdafx.h"
#pragma hdrstop

#include "vfs/FS_internal.h"
#include "vfs/PathEncoding.hpp"
#include "PosixPath.hpp"

#if defined(XR_PLATFORM_POSIX)
#include <sys/mman.h>
#endif
#include <sys/stat.h>
#include <fcntl.h>
#include <mutex>

#ifdef FS_DEBUG
static std::mutex g_file_mappings_lock;
u32 g_file_mapped_memory = 0;
u32 g_file_mapped_count = 0;
typedef xr_map<uintptr_t, std::pair<u32, shared_str>> FILE_MAPPINGS;
FILE_MAPPINGS g_file_mappings;

void register_file_mapping(void* address, const u32& size, pcstr file_name)
{
    std::lock_guard<std::mutex> guard(g_file_mappings_lock);
    const uintptr_t key = reinterpret_cast<uintptr_t>(address);
    FILE_MAPPINGS::const_iterator I = g_file_mappings.find(key);
    VERIFY(I == g_file_mappings.end());
    g_file_mappings.insert(std::make_pair(key, std::make_pair(size, shared_str(file_name))));

    // Msg ("++register_file_mapping(%2d): [0x%08x]%s", g_file_mapped_count + 1, *((u32*)&address), file_name);

    g_file_mapped_memory += size;
    ++g_file_mapped_count;
#ifdef USE_MEMORY_MONITOR
    // memory_monitor::monitor_alloc (addres,size,"file mapping");
    string512 temp;
    xr_sprintf(temp, sizeof(temp), "file mapping: %s", file_name);
    memory_monitor::monitor_alloc(address, size, temp);
#endif // USE_MEMORY_MONITOR
}

void unregister_file_mapping(void* address, const u32& size)
{
    std::lock_guard<std::mutex> guard(g_file_mappings_lock);
    const uintptr_t key = reinterpret_cast<uintptr_t>(address);
    FILE_MAPPINGS::iterator I = g_file_mappings.find(key);
    VERIFY(I != g_file_mappings.end());
    // VERIFY2 ((*I).second.first == size,make_string("file mapping sizes are different: %d ->
    // %d",(*I).second.first,size));
    g_file_mapped_memory -= (*I).second.first;
    --g_file_mapped_count;

    // Msg ("--unregister_file_mapping(%2d): [0x%08x]%s", g_file_mapped_count + 1, *((u32*)&address),
    // (*I).second.second.c_str());

    g_file_mappings.erase(I);

#ifdef USE_MEMORY_MONITOR
    memory_monitor::monitor_free(address);
#endif // USE_MEMORY_MONITOR
}

void dump_file_mappings()
{
    struct mapping_entry
    {
        uintptr_t addr;
        u32 size;
        shared_str name;
    };
    xr_vector<mapping_entry> snapshot;
    {
        std::lock_guard<std::mutex> guard(g_file_mappings_lock);
        snapshot.reserve(g_file_mappings.size());
        for (const auto& entry : g_file_mappings)
            snapshot.push_back({entry.first, entry.second.first, entry.second.second});
    }

    Msg("* active file mappings (%zu):", snapshot.size());
    for (const auto& entry : snapshot)
        Msg("* [0x%zx][%u][%s]", static_cast<size_t>(entry.addr), entry.size, entry.name.c_str());
}
#endif // DEBUG
//////////////////////////////////////////////////////////////////////
// Tools
//////////////////////////////////////////////////////////////////////
//---------------------------------------------------
void VerifyPath(pcstr path)
{
    if (!path || !path[0])
        return;

    xr_string os_path = xray::vfs::ToPosixPath(path);
    for (size_t i = 1; i < os_path.size(); ++i)
    {
        if (os_path[i] != '/' && os_path[i] != '\\')
            continue;
        const char saved = os_path[i];
        os_path[i] = '\0';
        _mkdir(os_path.c_str());
        os_path[i] = saved;
    }
}

static int open_internal(pcstr fn, int& handle)
{
#if defined(XR_PLATFORM_POSIX)
    handle = xray::vfs::PosixOpenRead(fn);
    return (handle == -1);
#else
#error Select or add implementation for your platform
#endif
}

bool file_handle_internal(pcstr file_name, size_t& size, int& file_handle)
{
    if (open_internal(file_name, file_handle))
    {
        Sleep(1);
        if (open_internal(file_name, file_handle))
            return (false);
    }

    size = _filelength(file_handle);
    return (true);
}

void* FileDownload(pcstr file_name, const int& file_handle, size_t& file_size)
{
    void* buffer = xr_malloc(file_size);

    const auto r_bytes = _read(file_handle, buffer, file_size);
    R_ASSERT3(file_size == static_cast<size_t>(r_bytes), "Can't read from file : ", file_name);

    // file_size = r_bytes;

    R_ASSERT3(!_close(file_handle), "can't close file : ", file_name);

    return (buffer);
}

void* FileDownload(pcstr file_name, size_t* buffer_size)
{
    int file_handle;
    R_ASSERT3(file_handle_internal(file_name, *buffer_size, file_handle), "can't open file : ", file_name);

    return (FileDownload(file_name, file_handle, *buffer_size));
}

typedef char MARK[9];
IC void mk_mark(MARK& M, const char* S)
{
    strncpy_s(M, sizeof(M), S, 8);
}
void FileCompress(pcstr fn, pcstr sign, void* data, size_t size)
{
    MARK M;
    mk_mark(M, sign);

    const xr_string os_fn = xray::vfs::ToPosixPath(fn);
    int H = _open(os_fn.c_str(), O_BINARY | O_CREAT | O_WRONLY | O_TRUNC, S_IREAD | S_IWRITE);
    R_ASSERT2(H > 0, fn);
    std::ignore = _write(H, &M, 8);
    _writeLZ(H, data, size);
    _close(H);
}

void* FileDecompress(pcstr fn, pcstr sign, size_t* size)
{
    MARK M, F;
    mk_mark(M, sign);

    int H = xray::vfs::PosixOpenRead(fn);
    R_ASSERT2(H > 0, fn);
    std::ignore = _read(H, &F, 8);
    if (strncmp(M, F, 8) != 0)
    {
        F[8] = 0;
        Msg("FATAL: signatures doesn't match, file(%s) / requested(%s)", F, sign);
    }
    R_ASSERT(strncmp(M, F, 8) == 0);

    void* ptr = 0;
    const size_t file_len = _filelength(H);
    R_ASSERT(file_len >= 8);
    const size_t SZ = _readLZ(H, ptr, file_len - 8);
    _close(H);
    if (size)
        *size = SZ;
    return ptr;
}

// pack stream
CPackReader::~CPackReader()
{
#ifdef FS_DEBUG
    unregister_file_mapping(base_address, Size);
#endif // DEBUG
#if defined(XR_PLATFORM_POSIX)
    ::munmap(base_address, Size);
#else
#error Select or add implementation for your platform
#endif
};
//---------------------------------------------------
// file stream
CFileReader::CFileReader(pcstr name)
{
    data = (char*)FileDownload(name, (size_t*)&Size);
    Pos = 0;
};
CFileReader::~CFileReader()
{
    xr_free(data);
};
//---------------------------------------------------
// compressed stream
CCompressedReader::CCompressedReader(const char* name, const char* sign)
{
    data = (char*)FileDecompress(name, sign, (size_t*)&Size);
    Pos = 0;
}
CCompressedReader::~CCompressedReader()
{
    xr_free(data);
};
CVirtualFileRW::CVirtualFileRW(pcstr cFileName)
{
#if defined(XR_PLATFORM_POSIX)
    hSrcFile = xray::vfs::PosixOpenReadWriteCreate(cFileName, S_IRUSR | S_IWUSR | S_IRGRP | S_IROTH);
    R_ASSERT3(hSrcFile != -1, cFileName, xrDebug::ErrorToString(GetLastError()));
    struct stat file_info;
    ::fstat(hSrcFile, &file_info);
    Size = file_info.st_size;
    R_ASSERT3(Size, cFileName, xrDebug::ErrorToString(GetLastError()));
    data = (char*)::mmap(NULL, Size, PROT_READ | PROT_WRITE, MAP_SHARED, hSrcFile, 0);
    R_ASSERT3(data && data != MAP_FAILED, cFileName, xrDebug::ErrorToString(GetLastError()));
#else
#error Select or add implementation for your platform
#endif
#ifdef FS_DEBUG
    register_file_mapping(data, Size, cFileName);
#endif // DEBUG
}

CVirtualFileRW::~CVirtualFileRW()
{
#ifdef FS_DEBUG
    unregister_file_mapping(data, Size);
#endif // DEBUG
#if defined(XR_PLATFORM_POSIX)
    ::munmap((void*)data, Size);
    ::close(hSrcFile);
    hSrcFile = -1;
#else
#error Select or add implementation for your platform
#endif
}

CVirtualFileReader::CVirtualFileReader(pcstr cFileName)
{
#if defined(XR_PLATFORM_POSIX)
    hSrcFile = xray::vfs::PosixOpenRead(cFileName);
    R_ASSERT3(hSrcFile != -1, cFileName, xrDebug::ErrorToString(GetLastError()));
    struct stat file_info;
    ::fstat(hSrcFile, &file_info);
    Size = static_cast<size_t>(file_info.st_size);
    R_ASSERT3(Size, cFileName, xrDebug::ErrorToString(GetLastError()));
    data = (char*)::mmap(NULL, Size, PROT_READ, MAP_SHARED, hSrcFile, 0);
    R_ASSERT3(data && data != MAP_FAILED, cFileName, xrDebug::ErrorToString(GetLastError()));
#else
#error Select or add implementation for your platform
#endif

#ifdef FS_DEBUG
    register_file_mapping(data, Size, cFileName);
#endif // DEBUG
}

CVirtualFileReader::~CVirtualFileReader()
{
#ifdef FS_DEBUG
    unregister_file_mapping(data, Size);
#endif // DEBUG
#if defined(XR_PLATFORM_POSIX)
    ::munmap((void*)data, Size);
    ::close(hSrcFile);
    hSrcFile = -1;
#else
#error Select or add implementation for your platform
#endif
}
