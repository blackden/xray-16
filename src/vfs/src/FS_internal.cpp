// OS-backed streams split out of core/FS.cpp (M2.2 #24): file/pack/mmap readers, LZ file
// (de)compression and directory creation. Pure in-memory streams stay in `core`.
#include "stdafx.h"
#pragma hdrstop

#include "vfs/FS_internal.h"

#if defined(XR_PLATFORM_POSIX)
#include <sys/mman.h>
#endif
#include <sys/stat.h>
#include <fcntl.h>

#ifdef FS_DEBUG
u32 g_file_mapped_memory = 0;
u32 g_file_mapped_count = 0;
typedef xr_map<u32, std::pair<u32, shared_str>> FILE_MAPPINGS;
FILE_MAPPINGS g_file_mappings;

void register_file_mapping(void* address, const u32& size, pcstr file_name)
{
    FILE_MAPPINGS::const_iterator I = g_file_mappings.find(*(u32*)&address);
    VERIFY(I == g_file_mappings.end());
    g_file_mappings.insert(std::make_pair(*(u32*)&address, std::make_pair(size, shared_str(file_name))));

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
    FILE_MAPPINGS::iterator I = g_file_mappings.find(*(u32*)&address);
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
    Msg("* active file mappings (%d):", g_file_mappings.size());

    FILE_MAPPINGS::const_iterator I = g_file_mappings.begin();
    FILE_MAPPINGS::const_iterator E = g_file_mappings.end();
    for (; I != E; ++I)
        Msg("* [0x%08x][%d][%s]", (*I).first, (*I).second.first, (*I).second.second.c_str());
}
#endif // DEBUG
//////////////////////////////////////////////////////////////////////
// Tools
//////////////////////////////////////////////////////////////////////
//---------------------------------------------------
void VerifyPath(pcstr path)
{
    string1024 tmp;
    for (int i = 0; path[i]; i++)
    {
        if (path[i] != _DELIMITER || i == 0)
            continue;
        CopyMemory(tmp, path, i);
        tmp[i] = 0;
        convert_path_separators(tmp);
        _mkdir(tmp);
    }
}

static int open_internal(pcstr fn, int& handle)
{
#if defined(XR_PLATFORM_POSIX)
    pstr conv_fn = xr_strdup(fn);
    convert_path_separators(conv_fn);
    handle = open(conv_fn, _O_RDONLY);
    xr_free(conv_fn);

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

    int H = _open(fn, O_BINARY | O_CREAT | O_WRONLY | O_TRUNC, S_IREAD | S_IWRITE);
    R_ASSERT2(H > 0, fn);
    std::ignore = _write(H, &M, 8);
    _writeLZ(H, data, size);
    _close(H);
}

void* FileDecompress(pcstr fn, pcstr sign, size_t* size)
{
    MARK M, F;
    mk_mark(M, sign);

    int H = _open(fn, O_BINARY | O_RDONLY);
    R_ASSERT2(H > 0, fn);
    std::ignore = _read(H, &F, 8);
    if (strncmp(M, F, 8) != 0)
    {
        F[8] = 0;
        Msg("FATAL: signatures doesn't match, file(%s) / requested(%s)", F, sign);
    }
    R_ASSERT(strncmp(M, F, 8) == 0);

    void* ptr = 0;
    const size_t SZ = _readLZ(H, ptr, _filelength(H) - 8);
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
    pstr conv_path = xr_strdup(cFileName);
    convert_path_separators(conv_path);
    hSrcFile = ::open(conv_path, O_RDWR | O_CREAT,
                      S_IRUSR | S_IWUSR | S_IRGRP |
                          S_IROTH); // за такое использование указателя нужно убивать, но пока пусть будет
    xr_free(conv_path);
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
    pstr conv_path = xr_strdup(cFileName);
    convert_path_separators(conv_path);
    hSrcFile = ::open(conv_path, O_RDONLY | O_CREAT,
                      S_IRUSR | S_IWUSR | S_IRGRP |
                          S_IROTH); // за такое использование указателя нужно убивать, но пока пусть будет
    xr_free(conv_path);
    R_ASSERT3(hSrcFile != -1, cFileName, xrDebug::ErrorToString(GetLastError()));
    struct stat file_info;
    ::fstat(hSrcFile, &file_info);
    Size = (int)file_info.st_size;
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
