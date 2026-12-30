// LocatorAPI.cpp: implementation of the CLocatorAPI class.
//
//////////////////////////////////////////////////////////////////////

#include "stdafx.h"
#pragma hdrstop // huh?

#if defined(XR_PLATFORM_POSIX)
#include <dirent.h>
#include <glob.h>
#endif

#include "vfs/FS_internal.h"
#include "vfs/PathEncoding.hpp"
#include "PosixPath.hpp"
#include "vfs/stream_reader.h"
#include "vfs/file_stream_reader.h"
#include <chrono>
#include <mutex>
#include "core/Crypto/trivial_encryptor.h"
#include "core/OsPaths.h"

constexpr size_t VFS_STANDARD_FILE = std::numeric_limits<size_t>::max();

const u32 BIG_FILE_READER_WINDOW_SIZE = 1024 * 1024;

xr_unique_ptr<CLocatorAPI> xr_FS;

#ifdef _EDITOR
static constexpr pcstr FSLTX = "fs.ltx"
#else
static constexpr pcstr FSLTX = "fsgame.ltx";
#endif

    struct _open_file
{
    union
    {
        IReader* _reader{nullptr};
        CStreamReader* _stream_reader;
    };
    shared_str _fn;
    u32 _used{0};
};

template <typename T> struct eq_pointer;

template <> struct eq_pointer<IReader>
{
    IReader* _val;
    eq_pointer(IReader* p) : _val(p) {}
    bool operator()(_open_file& itm) const { return _val == itm._reader; }
};

template <> struct eq_pointer<CStreamReader>
{
    CStreamReader* _val;
    eq_pointer(CStreamReader* p) : _val(p) {}
    bool operator()(_open_file& itm) const { return _val == itm._stream_reader; }
};

struct eq_fname_free
{
    shared_str _val;
    eq_fname_free(shared_str s) : _val(s) {}
    bool operator()(_open_file& itm) const { return _val == itm._fn && itm._reader == nullptr; }
};

struct eq_fname_check
{
    shared_str _val;
    eq_fname_check(shared_str s) : _val(s) {}
    bool operator()(_open_file& itm) const { return _val == itm._fn && itm._reader != nullptr; }
};

xr_vector<_open_file> g_open_files;
static std::mutex g_open_files_lock;

void _check_open_file(const shared_str& _fname)
{
    auto it = std::find_if(g_open_files.begin(), g_open_files.end(), eq_fname_check(_fname));
    if (it != g_open_files.end())
        Log("file opened at least twice", _fname.c_str());
}

_open_file& find_free_item(const shared_str& _fname)
{
    auto it = std::find_if(g_open_files.begin(), g_open_files.end(), eq_fname_free(_fname));
    if (it == g_open_files.end())
    {
        g_open_files.resize(g_open_files.size() + 1);
        _open_file& _of = g_open_files.back();
        _of._fn = _fname;
        _of._used = 0;
        return _of;
    }
    return *it;
}

void setup_reader(CStreamReader* _r, _open_file& _of)
{
    _of._stream_reader = _r;
}
void setup_reader(IReader* _r, _open_file& _of)
{
    _of._reader = _r;
}
template <typename T> void _register_open_file(T* _r, pcstr _fname)
{
    std::lock_guard<std::mutex> guard(g_open_files_lock);

    shared_str f = _fname;
    _check_open_file(f);

    _open_file& _of = find_free_item(_fname);
    setup_reader(_r, _of);
    _of._used += 1;
}

template <typename T> void _unregister_open_file(T* _r)
{
    std::lock_guard<std::mutex> guard(g_open_files_lock);

    auto it = std::find_if(g_open_files.begin(), g_open_files.end(), eq_pointer<T>(_r));
    VERIFY(it != g_open_files.end());
    _open_file& _of = *it;
    _of._reader = nullptr;
}

void _dump_open_files(int mode)
{
    std::lock_guard<std::mutex> guard(g_open_files_lock);

    if (mode == 1)
    {
        for (const auto& file : g_open_files)
        {
            Log("----opened files");
            if (file._reader != nullptr)
                Msg("[%d] fname:%s", file._used, file._fn.c_str());
        }
    }
    else
    {
        Log("----un-used");
        for (const auto& file : g_open_files)
        {
            if (file._reader == nullptr)
                Msg("[%d] fname:%s", file._used, file._fn.c_str());
        }
    }
    Log("----total count = ", g_open_files.size());
}

CLocatorAPI::CLocatorAPI()
{
    m_Flags.zero();
#if defined(XR_PLATFORM_APPLE)
    dwAllocGranularity = getpagesize();
#elif defined(XR_PLATFORM_POSIX)
    dwAllocGranularity = sysconf(_SC_PAGE_SIZE);
#else
#error Select or add implementation for your platform
#endif
}

CLocatorAPI::~CLocatorAPI()
{
    VERIFY(0 == m_iLockRescan.load(std::memory_order_acquire));
}

const CLocatorAPI::file* CLocatorAPI::RegisterExternal(pcstr name)
{
    struct stat buffer;
    if (xray::vfs::PosixStat(name, &buffer) == -1)
        return nullptr;
    return Register(name, size_t(-1), 0, 0, buffer.st_size, buffer.st_size, u32(buffer.st_mtime));
}

const CLocatorAPI::file* CLocatorAPI::Register(pcstr name, size_t vfs, u32 crc, u32 ptr, u32 size_real,
                                               u32 size_compressed, u32 modif)
{
    ZoneScoped;
    std::lock_guard<std::recursive_mutex> guard(m_files_lock);

    string_path temp_file_name;
    xr_strcpy(temp_file_name, sizeof temp_file_name, name);
    xr_fs_strlwr(temp_file_name);

    restore_path_separators(temp_file_name);
    // Msg("Register[%d] [%s]",vfs,temp_file_name);

    // Register file
    file desc;
    // desc.name = xr_strlwr(xr_strdup(name));
    desc.name = temp_file_name;
    desc.vfs = vfs;
    desc.crc = crc;
    desc.ptr = ptr;
    desc.size_real = size_real;
    desc.size_compressed = size_compressed;
    desc.modif = modif & ~u32(0x3);
    // Msg("registering file %s - %d", name, size_real);
    // if file already exist - update info
    files_it I = m_files.find(desc);
    if (I != m_files.end())
    {
        //. Msg("-- file already scanned [%s]", I->name);
        desc.name = I->name;

        // sad but true, performance option
        // correct way is to erase and then insert new record:
        const_cast<file&>(*I) = desc;
        return &*I;
    }
    else
    {
        desc.name = xr_strdup(desc.name);
    }

    // otherwise insert file
    auto result = m_files.insert(desc).first;

    // Try to register folder(s)
    string_path temp;
    xr_strcpy(temp, sizeof temp, desc.name);
    string_path path;
    string_path folder;
    while (temp[0])
    {
        _splitpath(temp, path, folder, nullptr, nullptr);
        xr_strcat(path, folder);
        if (file_find_it(path) == m_files.end())
        {
            desc.name = xr_strdup(path);
            desc.vfs = VFS_STANDARD_FILE;
            desc.ptr = 0;
            desc.size_real = 0;
            desc.size_compressed = 0;
            desc.modif = u32(-1);
            std::pair<files_it, bool> I2 = m_files.insert(desc);

            cpcstr failureDescription = "Failed to register file in filesystem.\n"
                                        "First argument is the file we tried to insert, "
                                        "second is the file that prevented the insertion.";
            R_ASSERT4(I2.second, failureDescription, path, I2.first->name);
        }
        xr_strcpy(temp, sizeof temp, folder);
        if (xr_strlen(temp))
            temp[xr_strlen(temp) - 1] = 0;
    }
    return &*result;
}

#if defined(XR_PLATFORM_POSIX)
IReader* open_chunk(int fd, u32 ID, pcstr archiveName, size_t archiveSize, bool shouldDecrypt = false)
{
    u32 dwType;
    size_t dwSize = 0;
    ssize_t read_byte;
    ::lseek(fd, 0L, SEEK_SET);

    while (true)
    {
        read_byte = _read(fd, &dwType, 4);
        if (read_byte == -1)
            return nullptr;
        else if (read_byte == 0)
            return nullptr;

        u32 tempSize = 0;
        read_byte = _read(fd, &tempSize, 4);
        dwSize = tempSize;
        if (read_byte == -1)
            return nullptr;
        else if (read_byte == 0)
            return nullptr;

        if ((dwType & ~CFS_CompressMark) == ID)
        {
            u8* src_data = xr_alloc<u8>(dwSize);
            read_byte = _read(fd, src_data, dwSize);

            VERIFY(static_cast<size_t>(read_byte) == dwSize);
            if (dwType & CFS_CompressMark)
            {
                u8* dest = nullptr;
                size_t dest_sz = 0;

                if (shouldDecrypt)
                    g_trivial_encryptor.decode(src_data, dwSize, src_data);

                bool result = _decompressLZ(&dest, &dest_sz, src_data, dwSize, archiveSize);

                if (!result && shouldDecrypt)
                {
                    // Let's try to decode with RU key
                    g_trivial_encryptor.decode(src_data, dwSize, src_data, trivial_encryptor::key_flag::russian);
                    result = _decompressLZ(&dest, &dest_sz, src_data, dwSize, archiveSize);
                }
                R_ASSERT3(result, "Can't decompress archive", archiveName);

                xr_free(src_data);
                return xr_new<CTempReader>(dest, dest_sz, 0);
            }
            return xr_new<CTempReader>(src_data, dwSize, 0);
        }

        if (-1 == ::lseek(fd, dwSize, SEEK_CUR))
            return nullptr;
    }
    return nullptr;
};
#else
#error Select or add implementation for your platform
#endif

void CLocatorAPI::LoadArchive(archive& A, pcstr entrypoint)
{
    ZoneScoped;

    // Create base path
    string_path fs_entry_point;
    bool shouldDecrypt = false;
    fs_entry_point[0] = 0;
    if (A.header)
    {
        shared_str read_path = A.header->r_string("header", "entry_point");
        if (0 == xr_stricmp(read_path.c_str(), "gamedata"))
        {
            read_path = "$fs_root$";
            FS_Path* root = nullptr;
            if (get_path(read_path.c_str(), &root))
            {
                // R_ASSERT3 (root, "path not found ", read_path.c_str());
                xr_strcpy(fs_entry_point, sizeof fs_entry_point, root->m_Path);
            }
            xr_strcat(fs_entry_point, "gamedata" DELIMITER);
        }
        else
        {
            string256 alias_name;
            alias_name[0] = 0;
            R_ASSERT2(*read_path.c_str() == '$', read_path.c_str());

            int count = sscanf(read_path.c_str(), "%[^\\]s", alias_name);
            R_ASSERT2(count == 1, read_path.c_str());

            FS_Path* root = nullptr;
            if (get_path("$fs_root$", &root))
            {
                // R_ASSERT3 (root, "path not found ", alias_name);
                xr_strcpy(fs_entry_point, sizeof fs_entry_point, root->m_Path);
            }
            xr_strcat(fs_entry_point, sizeof fs_entry_point, read_path.c_str() + xr_strlen(alias_name) + 1);
        }
    }
    else
    {
        Msg("~ Found archive without ini header: %s", A.path.c_str());

        if (!strstr(A.path.c_str(), ".xdb"))
        {
            Msg("Assuming that [%s] is encrypted ShoC archive", A.path.c_str());
            shouldDecrypt = true;
        }
        FS_Path* root = nullptr;
        if (get_path("$fs_root$", &root))
        {
            // R_ASSERT3 (root, "path not found ", read_path.c_str());
            xr_strcpy(fs_entry_point, sizeof fs_entry_point, root->m_Path);
        }
        xr_strcat(fs_entry_point, "gamedata" DELIMITER);
    }
    if (entrypoint)
        xr_strcpy(fs_entry_point, sizeof fs_entry_point, entrypoint);

    // Read FileSystem
    A.open();
    IReader* hdr = open_chunk(A.hSrcFile, 1, A.path.c_str(), A.size, shouldDecrypt);

    R_ASSERT(hdr);

    while (!hdr->eof())
    {
        archive_file_header header{*hdr};

        string_path full;
        strconcat(full, fs_entry_point, header.name);
        Register(full, A.vfs_idx, header.crc, header.ptr, header.size_real, header.size_compr, A.modif);
    }
    hdr->close();
} //-V773

void CLocatorAPI::archive::open()
{
    struct stat file_info;
#if defined(XR_PLATFORM_POSIX)
    // Open the file
    if (hSrcFile >= 0)
        return;

    hSrcFile = xray::vfs::PosixOpenRead(path.c_str());
    R_ASSERT(hSrcFile != -1);
    ::fstat(hSrcFile, &file_info);
#ifdef XR_PLATFORM_APPLE
    modif = file_info.st_mtimespec.tv_sec;
#else
    modif = file_info.st_mtim.tv_sec;
#endif
#else
#error Select or add implementation for your platform
#endif
    size = file_info.st_size;
    R_ASSERT(size > 0);
}

void CLocatorAPI::archive::close()
{
#if defined(XR_PLATFORM_POSIX)
    ::close(hSrcFile);
    hSrcFile = -1;
#else
#error Select or add implementation for your platform
#endif
}

void CLocatorAPI::ProcessArchive(pcstr _path)
{
    ZoneScoped;

    // find existing archive
    shared_str path = _path;

    for (const auto& it : m_archives)
        if (it.path == path)
            return;

    m_archives.push_back(archive());
    archive& A = m_archives.back();
    A.vfs_idx = m_archives.size() - 1;
    A.path = path;

    A.open();

    // Read header
    bool bProcessArchiveLoading = true;
    IReader* hdr = open_chunk(A.hSrcFile, CFS_HeaderChunkID, A.path.c_str(), A.size);

    if (hdr)
    {
        A.header = xr_new<CInifile>(hdr, "archive_header");
        hdr->close();
        bProcessArchiveLoading = A.header->r_bool("header", "auto_load");
    }
    if (bProcessArchiveLoading || strstr(Core.Params, "-auto_load_arch"))
        LoadArchive(A);
    else
        A.close();
}

void CLocatorAPI::unload_archive(CLocatorAPI::archive& A)
{
    xr_vector<pstr> removed_names;
    {
        std::lock_guard<std::recursive_mutex> guard(m_files_lock);
        for (files_it I = m_files.begin(); I != m_files.end();)
        {
            if (I->vfs == A.vfs_idx)
            {
                removed_names.push_back(pstr(I->name));
                I = m_files.erase(I);
            }
            else
            {
                ++I;
            }
        }
    }
    for (pstr str : removed_names)
    {
#ifndef MASTER_GOLD
        Msg("unregistering file [%s]", str);
#endif // #ifndef MASTER_GOLD
        xr_free(str);
    }
    A.close();
}

bool ignore_name(const char* _name)
{
    if (!strcmp(_name, "Thumbs.db"))
        return true; // ignore windows hidden Thumbs.db
    if (!strcmp(_name, ".svn"))
        return true; // ignore ".svn" folders
    if (!strcmp(_name, ".vs"))
        return true; // ignore ".vs" folders
    const size_t len = strlen(_name);
#define ENDS_WITH(n) (len > sizeof(n) && !strcmp(_name + len - (sizeof(n) - 1), n))
    if (ENDS_WITH("Thumbs.db"))
        return true;
    if (ENDS_WITH(".VC.db"))
        return true;
    if (ENDS_WITH(".VC.opendb"))
        return true;
    if (ENDS_WITH(".sln"))
        return true;
    if (ENDS_WITH(".pdb"))
        return true;
    if (ENDS_WITH(".ipdb"))
        return true;
    if (ENDS_WITH(".iobj"))
        return true;
#undef ENDS_WITH
    return false;
}

void CLocatorAPI::ProcessOne(pcstr path, const _finddata_t& entry)
{
    ZoneScoped;

    string_path N;
#if defined(XR_PLATFORM_POSIX)
    xr_strcpy(N, sizeof N, entry.name);
#else
#error Specify code path for your platform
#endif
    xr_fs_strlwr(N);

    bool ignore = ignore_name(N);

    if (ignore)
        return;

    if (entry.attrib & _A_HIDDEN)
        return;

    if (entry.attrib & _A_SUBDIR)
    {
        if (bNoRecurse)
            return;
        if (0 == xr_strcmp(entry.name, "."))
            return;
        if (0 == xr_strcmp(entry.name, ".."))
            return;
        if (path[xr_strlen(path) - 1] != _DELIMITER || path[xr_strlen(path) - 1] != '/')
            xr_strcat(N, DELIMITER);
        Register(N, VFS_STANDARD_FILE, 0, 0, entry.size, entry.size, (u32)entry.time_write);
        Recurse(N);
    }
    else
    {
        if (strext(N) && (0 == strncmp(strext(N), ".db", 3) || 0 == strncmp(strext(N), ".xdb", 4)))
            ProcessArchive(N);
        else
            Register(N, VFS_STANDARD_FILE, 0, 0, entry.size, entry.size, (u32)entry.time_write);
    }
}

// we need to check for file existance
// because Unicode file names can
// be interpolated by FindNextFile()

bool ignore_path(pcstr _path)
{
#if defined(XR_PLATFORM_POSIX)
    const xr_string os_path = xray::vfs::ToPosixPath(_path);
    int h = ::open(os_path.c_str(), O_RDONLY | O_TRUNC, S_IRUSR | S_IWUSR | S_IRGRP | S_IROTH);
    if (h != -1)
    {
        ::close(h);
        return false;
    }
    else
        return true;
#else
#error Select or add implementation for your platform
#endif
}

namespace
{
xr_string NormalizeDiskOverrideKey(pcstr vfsPath)
{
    if (!vfsPath || !vfsPath[0])
        return {};
    xr_string key(vfsPath);
    std::replace(key.begin(), key.end(), '/', '\\');
    while (key.size() > 1 && key.back() == '\\')
        key.pop_back();
    return key;
}
} // namespace

void CLocatorAPI::ClearStaleDiskOverride(pcstr fname)
{
    xr_string old_os_path;
    if (!FindDiskPathOverride(fname, old_os_path))
        return;

    const xr_string new_os_path = xray::vfs::ToPosixPath(fname);
    if (old_os_path != new_os_path)
        ::unlink(old_os_path.c_str());
    EraseDiskPathOverride(fname);
}

void CLocatorAPI::SetDiskPathOverride(pcstr vfsPath, pcstr rawOsPath)
{
    const xr_string key = NormalizeDiskOverrideKey(vfsPath);
    if (!key.empty() && rawOsPath && rawOsPath[0])
    {
        std::lock_guard<std::recursive_mutex> guard(m_files_lock);
        m_disk_path_overrides[key] = rawOsPath;
    }
}

void CLocatorAPI::EraseDiskPathOverride(pcstr vfsPath)
{
    const xr_string key = NormalizeDiskOverrideKey(vfsPath);
    if (!key.empty())
    {
        std::lock_guard<std::recursive_mutex> guard(m_files_lock);
        m_disk_path_overrides.erase(key);
    }
}

void CLocatorAPI::EraseDiskPathOverridesInDir(pcstr vfsDir, bool recursive)
{
    const xr_string prefix = NormalizeDiskOverrideKey(vfsDir);
    if (prefix.empty())
        return;

    std::lock_guard<std::recursive_mutex> guard(m_files_lock);
    for (auto it = m_disk_path_overrides.begin(); it != m_disk_path_overrides.end();)
    {
        const xr_string& key = it->first;
        bool match = false;
        if (prefix == "\\")
        {
            if (key.size() > 1 && key[0] == '\\')
                match = recursive || (key.find('\\', 1) == xr_string::npos);
        }
        else if (key.size() > prefix.size() && key.compare(0, prefix.size(), prefix) == 0 && key[prefix.size()] == '\\')
        {
            match = recursive || (key.find('\\', prefix.size() + 1) == xr_string::npos);
        }
        if (match)
            it = m_disk_path_overrides.erase(it);
        else
            ++it;
    }
}

bool CLocatorAPI::FindDiskPathOverride(pcstr vfsPath, xr_string& outOsPath) const
{
    const xr_string key = NormalizeDiskOverrideKey(vfsPath);
    if (key.empty())
        return false;
    std::lock_guard<std::recursive_mutex> guard(m_files_lock);
    const auto it = m_disk_path_overrides.find(key);
    if (it == m_disk_path_overrides.end())
        return false;
    outOsPath = it->second;
    return true;
}

bool CLocatorAPI::Recurse(pcstr path)
{
    ZoneScoped;

    string_path scanPath = {0};
    xr_strcpy(scanPath, sizeof scanPath, path);
    xr_strcat(scanPath, ".xrignore");
    struct stat buffer{};
    if (!xray::vfs::PosixStat(scanPath, &buffer))
        return true;
    {
        xr_string override_dir;
        if (FindDiskPathOverride(path, override_dir))
        {
            xr_string ignore_os = override_dir;
            if (!ignore_os.empty() && ignore_os.back() != '/')
                ignore_os.push_back('/');
            ignore_os.append(".xrignore");
            if (::stat(ignore_os.c_str(), &buffer) == 0)
                return true;
        }
    }

    xr_strcpy(scanPath, sizeof scanPath, path);
    xr_strcat(scanPath, "*");
    _finddata_t findData;
#if defined(XR_PLATFORM_POSIX)
    glob_t globbuf{};

    int result = -1;
    xr_string override_dir;
    if (FindDiskPathOverride(path, override_dir))
    {
        xr_string pattern = override_dir;
        if (!pattern.empty() && pattern.back() != '/')
            pattern.push_back('/');
        pattern.push_back('*');
        result = glob(pattern.c_str(), GLOB_NOSORT, NULL, &globbuf);
    }
    else
    {
        const xr_string nfc_pattern = xray::vfs::ToPosixPath(scanPath);
        result = glob(nfc_pattern.c_str(), GLOB_NOSORT, NULL, &globbuf);
        if (result != 0)
        {
            xr_string nfc_dir = xray::vfs::ToPosixPath(path);
            while (nfc_dir.size() > 1 && nfc_dir.back() == '/')
                nfc_dir.pop_back();
            struct stat dir_st{};
            if (!nfc_dir.empty() && ::stat(nfc_dir.c_str(), &dir_st) != 0 && errno == ENOENT)
            {
                const xr_string nfd_pattern = xray::vfs::ToPosixNfdPath(scanPath);
                if (nfd_pattern != nfc_pattern)
                {
                    globfree(&globbuf);
                    globbuf = glob_t{};
                    result = glob(nfd_pattern.c_str(), GLOB_NOSORT, NULL, &globbuf);
                }
                if (result != 0)
                {
                    xr_string nfd_dir = xray::vfs::ToPosixNfdPath(path);
                    while (nfd_dir.size() > 1 && nfd_dir.back() == '/')
                        nfd_dir.pop_back();
                    if (nfd_dir.empty() || ::stat(nfd_dir.c_str(), &dir_st) != 0)
                    {
                        xr_string raw_pattern(scanPath);
                        std::replace(raw_pattern.begin(), raw_pattern.end(), '\\', '/');
                        if (raw_pattern != nfc_pattern && raw_pattern != nfd_pattern)
                        {
                            globfree(&globbuf);
                            globbuf = glob_t{};
                            result = glob(raw_pattern.c_str(), GLOB_NOSORT, NULL, &globbuf);
                        }
                    }
                }
            }
        }
    }

    if (0 != result)
    {
        globfree(&globbuf);
        return false;
    }

    intptr_t handle = globbuf.gl_pathc - 1;
#else
#error Select or add implementation for your platform
#endif

    rec_files.reserve(256);
    size_t oldSize = rec_files.size();
    intptr_t done = handle;
    while (done != -1)
    {
#if defined(XR_PLATFORM_POSIX)
        pcstr raw_os_path = globbuf.gl_pathv[handle - done];
        struct stat fi{};
        if (::stat(raw_os_path, &fi) != 0)
        {
            done--;
            continue;
        }
        const xr_string vfs_path = xray::vfs::FromPosixPath(raw_os_path);
        const size_t max_entry_len = std::min(sizeof(findData.name), sizeof(string_path) - 1);
        if (vfs_path.size() >= max_entry_len)
        {
            Msg("! FS: skipping path exceeding %zu bytes: %s", max_entry_len - 1, raw_os_path);
            done--;
            continue;
        }
        if (xray::vfs::ToPosixPath(vfs_path.c_str()) != raw_os_path)
            SetDiskPathOverride(vfs_path.c_str(), raw_os_path);
        else
            EraseDiskPathOverride(vfs_path.c_str());

        xr_strcpy(findData.name, sizeof(findData.name), vfs_path.c_str());
        findData.size = fi.st_size;
#ifdef XR_PLATFORM_APPLE
        findData.time_access = fi.st_atimespec.tv_sec;
        findData.time_create = fi.st_ctimespec.tv_sec;
        findData.time_write = fi.st_mtimespec.tv_sec;
#else
        findData.time_access = fi.st_atim.tv_sec;
        findData.time_create = fi.st_ctim.tv_sec;
        findData.time_write = fi.st_mtim.tv_sec;
#endif
        switch (fi.st_mode & S_IFMT)
        {
        case S_IFDIR:
            findData.attrib = _A_SUBDIR;
            break;
        case S_IFREG:
            findData.attrib = 0;
            break; // File
        default:
            findData.attrib = _A_HIDDEN;
            break; // Skip
        }
#else
#error Select or add implementation for your platform
#endif
        const bool ignore = ignore_name(findData.name);
        if (!ignore)
            rec_files.push_back(findData);
#if defined(XR_PLATFORM_POSIX)
        done--;
#else
#error Select or add implementation for your platform
#endif
    }
#if defined(XR_PLATFORM_POSIX)
    globfree(&globbuf);
#else
#error Select or add implementation for your platform
#endif
    size_t newSize = rec_files.size();
    if (newSize > oldSize)
    {
        std::sort(rec_files.begin() + oldSize, rec_files.end(),
                  [](const _finddata_t& x, const _finddata_t& y) { return xr_strcmp(x.name, y.name) < 0; });
        for (size_t i = oldSize; i < newSize; i++) // Don't replace this with range-based for!
            ProcessOne(path, rec_files[i]);        // only index-based for can work correctly here
        rec_files.erase(rec_files.begin() + oldSize, rec_files.end());
    }
    // insert self
    if (path[0] != '\0')
        Register(path, VFS_STANDARD_FILE, 0, 0, 0, 0, 0);

    return true;
}

bool file_handle_internal(pcstr file_name, size_t& size, int& file_handle);
void* FileDownload(pcstr file_name, const int& file_handle, size_t& file_size);

void CLocatorAPI::setup_fs_path(pcstr fs_name, string_path& fs_path)
{
    xr_strcpy(fs_path, fs_name ? fs_name : "");
    pstr slash = strrchr(fs_path, _DELIMITER);
    if (!slash)
        slash = strrchr(fs_path, '/');
    if (!slash)
    {
        xr_strcpy(fs_path, "");
        return;
    }

    *(slash + 1) = 0;
}

void CLocatorAPI::setup_fs_path(pcstr fs_name)
{
    string_path full_current_directory{};

#if defined(XR_PLATFORM_POSIX)
    using namespace xray::vfs;

    string_path cwd{};
    if (!getcwd(cwd, sizeof cwd))
        cwd[0] = 0;

    GameDataQuery query;
    query.cli_fsltx = fs_name;
    query.env_fsltx = getenv("OPENXRAY_FSGAME_LTX");
    query.cwd = cwd;
    query.exe_dir = Core.ApplicationPath;
    query.home_dir = getenv("HOME");
    query.pref_dir = nullptr; // core::GetUserPrefDir() creates directories: only on the fallback below
    query.install_dataroot_dir = CMAKE_INSTALL_FULL_DATAROOTDIR;
    query.exists = [](pcstr path) { return access(path, F_OK) == 0; };
    m_game_data = ResolveGameData(query);

    if (m_game_data.source != GameDataSource::PrefDir)
    {
        string_path fs_path;
        setup_fs_path(m_game_data.fsgame_ltx.c_str(), fs_path);
        if (fs_path[0] != 0)
        {
            char* tmp_path = realpath(fs_path, NULL);
            CHECK_OR_EXIT(tmp_path && tmp_path[0],
                          make_string("Cannot get realpath for \"%s\": %s", fs_path, strerror(errno)));
            std::snprintf(full_current_directory, sizeof full_current_directory, "%s", tmp_path);
            free(tmp_path);
        }
        else
            std::snprintf(full_current_directory, sizeof full_current_directory, "%s", cwd); // bare file name
    }
    else
    {
        {
            string_path pref_path{};
            CHECK_OR_EXIT(
                core::GetUserPrefDir("GSC Game World", "S.T.A.L.K.E.R. - Call of Pripyat", pref_path, sizeof pref_path),
                make_string("Cannot get user pref path: %s", strerror(errno)));
            m_game_data.fsgame_ltx = JoinPath(pref_path, FSLTX);
            m_game_data.game_root = ParentDir(m_game_data.fsgame_ltx.c_str());
            m_game_data.appdata_root = pref_path;

            /* A final decision must be made regarding the changed resources. Since only OpenGL shaders remain mandatory
             * for Linux for the entire trilogy, I propose adding shaders from
             * <CMAKE_INSTALL_FULL_DATAROOTDIR>/openxray/gamedata/shaders so that we remove unnecessary questions from
             * users who want to start the game using resources not from the proposed ~/.local/share/GSC Game World/Game
             * in this case, this section of code can be safely removed */
            chdir(pref_path);
            static constexpr pcstr install_dir = CMAKE_INSTALL_FULL_DATAROOTDIR;
            string_path tmp, tmp_link;
            xr_sprintf(tmp, "%sfsgame.ltx", pref_path);
            struct stat statbuf;
            ZeroMemory(&statbuf, sizeof(statbuf));
            /* First check if following symlinks returns success.
             * If it doesn't, additionally check if not following symlinks is successful (catches symlink itself being
             * broken),
             * -> delete the symlink if it is broken.
             * Then, make a new symlink to our resources.
             * TODO This doesn't account for other stat errors (EACCES, ENAMETOOLONG, ENOENT caused by missing path
             * component) */
            const auto link_or_log = [](pcstr target, pcstr link)
            {
                if (symlink(target, link) == 0)
                    return;
                const int err = errno; // save before Msg() can overwrite it
                Msg("! Cannot create symlink '%s' -> '%s': %s", link, target, strerror(err));
            };
            int res = stat(tmp, &statbuf);
            if (res != 0)
            {
                ZeroMemory(&statbuf, sizeof(statbuf));
                res = lstat(tmp, &statbuf);
                if (res == 0)
                    xr_unlink(tmp);
                xr_sprintf(tmp_link, "%s/openxray/fsgame.ltx", install_dir);
                link_or_log(tmp_link, tmp);
            }
            xr_sprintf(tmp, "%sgamedata/shaders/gpu", pref_path);
            ZeroMemory(&statbuf, sizeof(statbuf));
            res = stat(tmp, &statbuf);
            if (res != 0)
            {
                ZeroMemory(&statbuf, sizeof(statbuf));
                res = lstat(tmp, &statbuf);
                if (res == 0)
                    xr_unlink(tmp);
                else
                {
                    mkdir("gamedata", S_IRWXU | S_IRWXG | S_IROTH | S_IXOTH);
                    mkdir("gamedata/shaders", S_IRWXU | S_IRWXG | S_IROTH | S_IXOTH);
                }
                xr_sprintf(tmp_link, "%s/openxray/gamedata/shaders/gpu", install_dir);
                link_or_log(tmp_link, tmp);
            }

            std::snprintf(full_current_directory, sizeof full_current_directory, "%s", pref_path);
        }
    }
    const xr_string os_fs_root = full_current_directory;
    const xr_string vfs_fs_root = xray::vfs::FromPosixPath(os_fs_root.c_str());
    xray::vfs::MaybeRegisterOsRootPrefix(vfs_fs_root, os_fs_root);
    xr_strcpy(full_current_directory, sizeof full_current_directory, vfs_fs_root.c_str());
#else
#error Select or add implementation for your platform
#endif

    FS_Path* path = xr_new<FS_Path>(full_current_directory, "", "", "", 0);
    m_paths.emplace(xr_strdup("$fs_root$"), path);

    Msg("$fs_root$ = %s", full_current_directory);
    Msg("* FS: fsgame.ltx source #%d: %s", static_cast<int>(m_game_data.source) + 1, m_game_data.fsgame_ltx.c_str());
    if (!m_game_data.shader_overlay_dir.empty())
        Msg("* FS: shader overlay candidate: %s", m_game_data.shader_overlay_dir.c_str());
}

void CLocatorAPI::mount_shader_overlay()
{
    const xr_string& overlay = m_game_data.shader_overlay_dir;
    if (overlay.empty())
        return;

    FS_Path* shaders = nullptr;
    FS_Path* game_data = nullptr;
    if (!get_path("$game_shaders$", &shaders) || !get_path("$game_data$", &game_data))
        return;

    // fsgame.ltx points `$game_shaders$` somewhere other than `$game_data$/...`: respect it.
    if (!shaders->m_Root || xr_strcmp(shaders->m_Root, game_data->m_Path) != 0)
    {
        Msg("* FS: $game_shaders$ is set explicitly (%s), shader overlay skipped", shaders->m_Path);
        return;
    }

    // Game data already carries OpenXRay SDL_GPU shaders (pref-dir symlink, `-fsltx` golden setup
    // with a symlinked gamedata/, packaged install): keep them.
    string_path gpu_dir;
    strconcat(gpu_dir, shaders->m_Path, "gpu");
    const xr_string os_gpu_dir = xray::vfs::ToPosixPath(gpu_dir);
    if (access(os_gpu_dir.c_str(), F_OK) == 0)
        return;

    const xr_string vfs_overlay = xray::vfs::FromPosixPath(overlay.c_str());
    xray::vfs::MaybeRegisterOsRootPrefix(vfs_overlay, overlay);
    shaders->_set_root(vfs_overlay.c_str());
    bNoRecurse = !shaders->m_Flags.is(FS_Path::flRecurse);
    Recurse(shaders->m_Path);
    Msg("* FS: $game_shaders$ overlay = %s", shaders->m_Path);
}

void CLocatorAPI::mount_fonts_overlay()
{
    if (path_exist("$game_fonts$"))
        return;

    FS_Path* game_data = nullptr;
    if (!get_path("$game_data$", &game_data))
        return;

    string_path gamedata_fonts{};
    strconcat(gamedata_fonts, game_data->m_Path, "fonts");
    const xr_string os_gamedata_fonts = xray::vfs::ToPosixPath(gamedata_fonts);
    const bool has_gamedata_fonts = (access(os_gamedata_fonts.c_str(), F_OK) == 0);

    bool use_overlay = false;
    const xr_string& overlay = m_game_data.shader_overlay_dir;
    if (!has_gamedata_fonts && !overlay.empty())
    {
        xr_string os_overlay_fonts = overlay;
        if (os_overlay_fonts.back() != '/' && os_overlay_fonts.back() != '\\')
            os_overlay_fonts += '/';
        os_overlay_fonts += "fonts";
        if (access(os_overlay_fonts.c_str(), F_OK) == 0)
            use_overlay = true;
    }

    FS_Path* fonts = nullptr;
    if (use_overlay)
    {
        xr_string vfs_overlay = xray::vfs::FromPosixPath(overlay.c_str());
        if (!vfs_overlay.empty() && vfs_overlay.back() != _DELIMITER && vfs_overlay.back() != '/')
            vfs_overlay.push_back(_DELIMITER);
        xray::vfs::MaybeRegisterOsRootPrefix(vfs_overlay, overlay);
        fonts = xr_new<FS_Path>(vfs_overlay.c_str(), "fonts\\", "", "", FS_Path::flRecurse);
    }
    else
    {
        fonts = xr_new<FS_Path>(game_data->m_Path, "fonts\\", "", "", FS_Path::flRecurse);
    }

    if (has_gamedata_fonts || use_overlay)
    {
        bNoRecurse = !fonts->m_Flags.is(FS_Path::flRecurse);
        Recurse(fonts->m_Path);
    }
    m_paths.emplace(xr_strdup("$game_fonts$"), fonts);

    if (use_overlay)
        Msg("* FS: $game_fonts$ overlay = %s", fonts->m_Path);
}

void CLocatorAPI::mount_subdir_overlay(pcstr alias, pcstr subdir, bool log_mount)
{
    const xr_string& overlay = m_game_data.shader_overlay_dir;
    if (overlay.empty() || !alias || !subdir || !subdir[0])
        return;

    FS_Path* target = nullptr;
    if (!get_path(alias, &target) || !target->m_Path || !target->m_Path[0])
        return;

#if defined(XR_PLATFORM_POSIX)
    const xr_string os_overlay_dir = xray::vfs::JoinPath(overlay.c_str(), subdir);
    struct stat root_st{};
    if (::stat(os_overlay_dir.c_str(), &root_st) != 0 || !S_ISDIR(root_st.st_mode))
        return;

    const size_t target_prefix_len = xr_strlen(target->m_Path);
    size_t overlaid_count = 0;

    const auto walk_dir = [&](auto& self, const xr_string& os_dir, const xr_string& rel_prefix) -> void
    {
        const xr_string ignore_marker = xray::vfs::JoinPath(os_dir.c_str(), ".xrignore");
        struct stat ignore_st{};
        if (::stat(ignore_marker.c_str(), &ignore_st) == 0)
            return;

        DIR* dir = ::opendir(os_dir.c_str());
        if (!dir)
            return;

        xr_vector<xr_string> names;
        while (const dirent* ent = ::readdir(dir))
        {
            const pcstr name = ent->d_name;
            if (!name || name[0] == '.')
                continue;
            names.emplace_back(name);
        }
        ::closedir(dir);

        std::sort(names.begin(), names.end(), [](const xr_string& a, const xr_string& b) { return a < b; });

        for (const xr_string& name : names)
        {
            const xr_string child_os = xray::vfs::JoinPath(os_dir.c_str(), name.c_str());
            struct stat st{};
            if (::stat(child_os.c_str(), &st) != 0)
                continue;

            const xr_string child_rel =
                rel_prefix.empty() ? name : xray::vfs::JoinPath(rel_prefix.c_str(), name.c_str());

            if (S_ISDIR(st.st_mode))
            {
                self(self, child_os, child_rel);
                continue;
            }
            if (!S_ISREG(st.st_mode))
                continue;

            xr_string vfs_rel = xray::vfs::FromPosixPath(child_rel.c_str());
            xr_fs_strlwr(vfs_rel);
            if (ignore_name(vfs_rel.c_str()))
                continue;

            if (target_prefix_len + vfs_rel.size() >= sizeof(string_path))
            {
                Msg("! FS: skipping %s overlay path exceeding %zu bytes: %s", subdir, sizeof(string_path) - 1,
                    child_os.c_str());
                continue;
            }

            string_path vfs_path;
            strconcat(sizeof(vfs_path), vfs_path, target->m_Path, vfs_rel.c_str());
            xr_fs_strlwr(vfs_path);
            restore_path_separators(vfs_path);

            const file* existing = GetFileDesc(vfs_path);
            if (existing && existing->vfs == VFS_STANDARD_FILE)
                continue;

#ifdef XR_PLATFORM_APPLE
            const u32 modif = static_cast<u32>(st.st_mtimespec.tv_sec);
#else
            const u32 modif = static_cast<u32>(st.st_mtim.tv_sec);
#endif
            Register(vfs_path, VFS_STANDARD_FILE, 0, 0, static_cast<u32>(st.st_size), static_cast<u32>(st.st_size),
                     modif);
            SetDiskPathOverride(vfs_path, child_os.c_str());
            ++overlaid_count;
        }
    };

    walk_dir(walk_dir, os_overlay_dir, "");

    if (log_mount && overlaid_count > 0)
        Msg("* FS: %s overlay = %s (%zu files)", alias, os_overlay_dir.c_str(), overlaid_count);
#else
#error Select or add implementation for your platform
#endif
}

void CLocatorAPI::mount_config_overlay()
{
    mount_subdir_overlay("$game_config$", "configs", true);
}

void CLocatorAPI::mount_scripts_overlay()
{
    mount_subdir_overlay("$game_scripts$", "scripts", true);
}

void CLocatorAPI::apply_overlay_path()
{
    pcstr arg = strstr(Core.Params, "-overlaypath ");
    if (!arg)
        return;

    string1024 c_newAppPathRoot{};
    if (sscanf(arg + xr_strlen("-overlaypath "), "%1023[^ ] ", c_newAppPathRoot) != 1 || !c_newAppPathRoot[0])
    {
        Msg("! FS: -overlaypath without a directory, ignored");
        return;
    }
    // FS_Path keeps VFS CP1251 + backslash form internally: convert OS UTF-8 -> VFS CP1251
    // and register any non-CP1251 OS root prefix so subsequent ToPosixPath() calls preserve it.
    const xr_string os_overlay_root = c_newAppPathRoot;
    const xr_string vfs_overlay_root = xray::vfs::FromPosixPath(os_overlay_root.c_str());
    xray::vfs::MaybeRegisterOsRootPrefix(vfs_overlay_root, os_overlay_root);

    FS_Path* pLogsPath = nullptr;
    FS_Path* pAppdataPath = nullptr;
    get_path("$logs$", &pLogsPath);
    get_path("$app_data_root$", &pAppdataPath);

    if (pLogsPath)
        pLogsPath->_set_root(vfs_overlay_root.c_str());
    if (!pAppdataPath)
        return;

    // Children (`$game_saves$`, `$screenshots$`, `$downloads$`, ...) were built with
    // m_Root == old `$app_data_root$`->m_Path; move them along, or they keep writing to the old place.
    const xr_string old_appdata = pAppdataPath->m_Path;
    pAppdataPath->_set_root(vfs_overlay_root.c_str());

    const bool appdata_recurse = pAppdataPath->m_Flags.is(FS_Path::flRecurse);
    xr_vector<FS_Path*> rebased;
    for (const auto& [alias, path] : m_paths)
    {
        if (path == pAppdataPath || path == pLogsPath || !path->m_Root)
            continue;
        if (0 != strncmp(path->m_Root, old_appdata.c_str(), old_appdata.size()))
            continue;
        string_path new_root;
        strconcat(new_root, pAppdataPath->m_Path, path->m_Root + old_appdata.size());
        path->_set_root(new_root);
        rebased.push_back(path);
        Msg("* FS: -overlaypath: %s -> %s", alias, path->m_Path);
    }

    rescan_path(pAppdataPath->m_Path, appdata_recurse);
    if (!appdata_recurse)
    {
        for (FS_Path* path : rebased)
            rescan_path(path->m_Path, path->m_Flags.is(FS_Path::flRecurse));
    }
}

IReader* CLocatorAPI::setup_fs_ltx(pcstr fs_name)
{
    setup_fs_path(fs_name);

    // if (m_Flags.is(flTargetFolderOnly)) {
    // append_path ("$fs_root$", "", 0, FALSE);
    // return (0);
    // }

    // Resolved by setup_fs_path(): -fsltx > $OPENXRAY_FSGAME_LTX > CWD > macOS locations > pref dir.
    pcstr fs_file_name = m_game_data.fsgame_ltx.empty() ? FSLTX : m_game_data.fsgame_ltx.c_str();

    Log("using fs-ltx", fs_file_name);

    int file_handle;
    size_t file_size;
    CHECK_OR_EXIT(xray::vfs::OpenOsFileHandle(fs_file_name, file_size, file_handle),
                  make_string("Cannot open file \"%s\".\nCheck your working folder.", fs_file_name));

    void* buffer = FileDownload(fs_file_name, file_handle, file_size);
    IReader* result = xr_new<CTempReader>(buffer, file_size, 0);

#ifdef DEBUG
    if (result && m_Flags.is(flBuildCopy | flReady))
        copy_file_to_build(result, fs_file_name);
#endif // DEBUG

    if (m_Flags.test(flDumpFileActivity))
        _register_open_file(result, fs_file_name);

    return result;
}

void CLocatorAPI::_initialize(u32 flags, pcstr target_folder, pcstr fs_name)
{
    ZoneScoped;

    char _delimiter = '|'; //','
    if (m_Flags.is(flReady))
        return;
    CTimer t;
    t.Start();
    Log("Initializing File System...");
    const size_t M1 = Memory.mem_usage();

    m_Flags.set(flags, true);

    // scan root directory
    string4096 buf;

    // append application path
    if (m_Flags.is(flScanAppRoot))
    {
        const xr_string vfs_app_root = xray::vfs::FromPosixPath(Core.ApplicationPath);
        xray::vfs::MaybeRegisterOsRootPrefix(vfs_app_root, Core.ApplicationPath);
        append_path("$app_root$", vfs_app_root.c_str(), nullptr, false);
    }

    //-----------------------------------------------------------
    // append application data path
    // target folder
    if (m_Flags.is(flTargetFolderOnly))
    {
        append_path("$target_folder$", target_folder, nullptr, true);
    }
    else
    {
        ZoneScopedN("Process FS ltx");
        IReader* pFSltx = setup_fs_ltx(fs_name);

        // append all pathes
        string_path id, root, add, def, capt;
        pcstr lp_add, lp_def, lp_capt;
        string16 b_v;
        string4096 temp;

        while (!pFSltx->eof())
        {
            ZoneScopedN("Read string");

            pFSltx->r_string(buf, sizeof buf);
            if (buf[0] == ';')
                continue;

            _GetItem(buf, 0, id, '=');

            if (!m_Flags.is(flBuildCopy) && 0 == xr_strcmp(id, "$build_copy$"))
                continue;

            _GetItem(buf, 1, temp, '=');
            int cnt = _GetItemCount(temp, _delimiter);
            R_ASSERT2(cnt >= 3, temp);
            u32 fl = 0;
            _GetItem(temp, 0, b_v, _delimiter);

            if (CInifile::isBool(b_v))
                fl |= FS_Path::flRecurse;

            _GetItem(temp, 1, b_v, _delimiter);
            if (CInifile::isBool(b_v))
                fl |= FS_Path::flNotif;

            _GetItem(temp, 2, root, _delimiter);
            _GetItem(temp, 3, add, _delimiter);
            _GetItem(temp, 4, def, _delimiter);
            _GetItem(temp, 5, capt, _delimiter);
            xr_strlwr(id);

            xr_fs_strlwr(root);
            lp_add = cnt >= 4 ? xr_fs_strlwr(add) : 0;
            lp_def = cnt >= 5 ? def : 0;
            lp_capt = cnt >= 6 ? capt : 0;

            auto p_it = m_paths.find(root);

            FS_Path* P =
                xr_new<FS_Path>(p_it != m_paths.end() ? p_it->second->m_Path : root, lp_add, lp_def, lp_capt, fl);
            bNoRecurse = !(fl & FS_Path::flRecurse);
            Recurse(P->m_Path);
            auto I = m_paths.emplace(xr_strdup(id), P);
#ifndef DEBUG
            m_Flags.set(flCacheFiles, false);
#endif // DEBUG

            CHECK_OR_EXIT(I.second, "The file 'fsgame.ltx' is corrupted (it contains duplicated lines).\n"
                                    "Please reinstall the game or fix the problem manually.");
        }
        r_close(pFSltx);
        R_ASSERT(path_exist("$app_data_root$"));
        mount_shader_overlay();
        mount_fonts_overlay();
        mount_config_overlay();
        mount_scripts_overlay();
    };

    const size_t M2 = Memory.mem_usage();
    size_t files_count = 0;
    {
        std::lock_guard<std::recursive_mutex> guard(m_files_lock);
        files_count = m_files.size();
    }
    Msg("FS: %zu files cached %zu archives, %zuKb memory used.", files_count, m_archives.size(), (M2 - M1) / 1024);

    m_Flags.set(flReady, true);

    Msg("Init FileSystem %f sec", t.GetElapsed_sec());
    //-----------------------------------------------------------
    apply_overlay_path();

    rec_files.clear();
    //-----------------------------------------------------------

    {
        // `core` does not resolve aliases (M2.2 #24): hand it the crash-report directories in OS UTF-8.
        string_path dir{};
        const xr_string os_logs_dir = update_path(dir, "$logs$", "", false) ? xray::vfs::ToPosixPath(dir) : xr_string{};
        xrDebug::SetLogsDirectory(os_logs_dir.c_str());
        string_path reports{};
        const xr_string os_reports_dir =
            update_path(reports, "$app_data_root$", "reports", false) ? xray::vfs::ToPosixPath(reports) : xr_string{};
        xrDebug::SetReportsDirectory(os_reports_dir.c_str());
    }

    CreateLog(nullptr != strstr(Core.Params, "-nolog"));
    xrDebug::OnFilesystemInitialized();
    m_init_time_ms = std::chrono::duration<double, std::milli>(t.getElapsedTime()).count();
}

void CLocatorAPI::_destroy()
{
    ZoneScoped;

    // Close the log first: w_close(LogWriter) re-registers the log file (and its parent
    // folders) into m_files, so it must run before m_files is freed, or those entries leak.
    _dump_open_files(1);
    CloseLog();
    {
        std::lock_guard<std::mutex> guard(g_open_files_lock);
        xr_vector<_open_file>{}.swap(g_open_files);
    }

    {
        std::lock_guard<std::recursive_mutex> guard(m_files_lock);
        for (auto& it : m_files)
        {
            auto str = pstr(it.name);
            xr_free(str);
        }
        m_files.clear();
        m_disk_path_overrides.clear();
    }

    for (auto& it : m_paths)
    {
        auto str = pstr(it.first);
        xr_free(str);
        xr_delete(it.second);
    }
    m_paths.clear();

    for (auto& it : m_archives)
    {
        xr_delete(it.header);
        it.close();
    }
    m_archives.clear();
    xray::vfs::ClearOsRootPrefixes();
    m_rescan_pending.store(false, std::memory_order_release);
    m_init_time_ms = 0.0;
}

const CLocatorAPI::file* CLocatorAPI::GetFileDesc(pcstr path)
{
    check_pathes();
    std::lock_guard<std::recursive_mutex> guard(m_files_lock);
    auto it = file_find_it(path);
    return it != m_files.end() ? &*it : nullptr;
}

FileStatus CLocatorAPI::exist(pcstr fn, FSType fsType /*= FSType::Virtual*/)
{
    if ((fsType & FSType::Virtual) == FSType::Virtual)
    {
        check_pathes();
        std::lock_guard<std::recursive_mutex> guard(m_files_lock);
        auto it = file_find_it(fn);
        if (it != m_files.end())
            return FileStatus(true, false);
    }
    if ((fsType & FSType::External) == FSType::External)
    {
        struct stat buffer;
        return FileStatus(xray::vfs::PosixStat(fn, &buffer) == 0, true);
    }
    return FileStatus(false, false);
}

FileStatus CLocatorAPI::exist(pcstr path, pcstr name, FSType fsType /*= FSType::Virtual*/)
{
    string_path temp;
    update_path(temp, path, name);
    return exist(temp, fsType);
}

FileStatus CLocatorAPI::exist(string_path& fn, pcstr path, pcstr name, FSType fsType /*= FSType::Virtual*/)
{
    update_path(fn, path, name);
    return exist(fn, fsType);
}

FileStatus CLocatorAPI::exist(string_path& fn, pcstr path, pcstr name, pcstr ext, FSType fsType /*= FSType::Virtual*/)
{
    string_path nm;
    strconcat(sizeof nm, nm, name, ext);
    update_path(fn, path, nm);
    return exist(fn, fsType);
}

xr_vector<pstr>* CLocatorAPI::file_list_open(pcstr initial, pcstr folder, u32 flags)
{
    string_path N;
    R_ASSERT(initial && initial[0]);
    update_path(N, initial, folder);
    return file_list_open(N, flags);
}

xr_vector<pstr>* CLocatorAPI::file_list_open(pcstr _path, u32 flags)
{
    R_ASSERT(_path);
    VERIFY(flags);
    check_pathes();

    string_path N;

    if (path_exist(_path))
        update_path(N, _path, "");
    else
        xr_strcpy(N, sizeof N, _path);

    std::lock_guard<std::recursive_mutex> guard(m_files_lock);

    file desc;
    desc.name = N;
    files_it I = m_files.find(desc);
    if (I == m_files.end())
        return nullptr;

    xr_vector<char*>* dest = xr_new<xr_vector<char*>>();

    size_t base_len = xr_strlen(N);
    for (++I; I != m_files.end(); ++I)
    {
        const file& entry = *I;
        if (0 != strncmp(entry.name, N, base_len))
            break; // end of list
        const char* end_symbol = entry.name + xr_strlen(entry.name) - 1;
        if (*end_symbol != _DELIMITER)
        {
            // file
            if ((flags & FS_ListFiles) == 0)
                continue;

            const char* entry_begin = entry.name + base_len;
            if (flags & FS_RootOnly && strchr(entry_begin, _DELIMITER))
                continue; // folder in folder
            dest->push_back(xr_strdup(entry_begin));
            pstr fname = dest->back();
            if (flags & FS_ClampExt)
                if (nullptr != strext(fname))
                    *strext(fname) = 0;
        }
        else
        {
            // folder
            if ((flags & FS_ListFolders) == 0)
                continue;
            const char* entry_begin = entry.name + base_len;

            if (flags & FS_RootOnly && strchr(entry_begin, _DELIMITER) != end_symbol)
                continue; // folder in folder

            dest->push_back(xr_strdup(entry_begin));
        }
    }
    return dest;
}

void CLocatorAPI::file_list_close(xr_vector<pstr>*& lst)
{
    if (lst)
    {
        for (xr_vector<char*>::iterator I = lst->begin(); I != lst->end(); ++I)
            xr_free(*I);
        xr_delete(lst);
    }
}

size_t CLocatorAPI::file_list(FS_FileSet& dest, pcstr path, u32 flags /*= FS_ListFiles*/, pcstr mask /*= nullptr*/)
{
    R_ASSERT(path);
    VERIFY(flags);
    check_pathes();

    string_path N;
    if (path_exist(path))
        update_path(N, path, "");
    else
        xr_strcpy(N, sizeof N, path);

    xr_vector<xr_string> masks;
    if (mask && mask[0] && strchr(mask, ',') != nullptr && strchr(mask, '*') == nullptr && strchr(mask, '?') == nullptr)
    {
        xr_string literal_mask(mask);
        _Trim(literal_mask);
        if (!literal_mask.empty())
            masks.push_back(std::move(literal_mask));
    }
    else
    {
        _SequenceToList(masks, mask);
    }
    bool b_mask = !masks.empty();

    std::lock_guard<std::recursive_mutex> guard(m_files_lock);

    file desc;
    desc.name = N;
    files_it dir_it = m_files.find(desc);
    if (dir_it == m_files.end())
        return 0;

    size_t base_len = xr_strlen(N);
    auto scan_entries = [&](const xr_vector<xr_string>& active_masks, bool list_folders) -> bool
    {
        bool matched_file = false;
        files_it I = dir_it;
        for (++I; I != m_files.end(); ++I)
        {
            const file& entry = *I;
            if (0 != strncmp(entry.name, N, base_len))
                break; // end of list
            pcstr end_symbol = entry.name + xr_strlen(entry.name) - 1;
            if (*end_symbol != _DELIMITER)
            {
                // file
                if ((flags & FS_ListFiles) == 0)
                    continue;
                pcstr entry_begin = entry.name + base_len;
                if (flags & FS_RootOnly && strchr(entry_begin, _DELIMITER))
                    continue; // folder in folder
                // check extension
                if (b_mask)
                {
                    bool bOK = false;
                    for (const auto& it : active_masks)
                    {
                        if (PatternMatch(entry_begin, it.c_str()))
                        {
                            bOK = true;
                            break;
                        }
                    }
                    if (!bOK)
                        continue;
                }
                matched_file = true;
                FS_File file;
                if (flags & FS_ClampExt)
                    file.name = EFS.ChangeFileExt(entry_begin, "");
                else
                    file.name = entry_begin;
                u32 fl = entry.vfs != VFS_STANDARD_FILE ? FS_File::flVFS : 0;
                file.size = entry.size_real;
                file.time_write = entry.modif;
                file.attrib = fl;
                dest.insert(file);
            }
            else if (list_folders)
            {
                // folder
                if ((flags & FS_ListFolders) == 0)
                    continue;
                pcstr entry_begin = entry.name + base_len;

                if (flags & FS_RootOnly && strchr(entry_begin, _DELIMITER) != end_symbol)
                    continue; // folder in folder
                u32 fl = FS_File::flSubDir | (entry.vfs ? FS_File::flVFS : 0);
                dest.insert(FS_File(entry_begin, entry.size_real, entry.modif, fl));
            }
        }
        return matched_file;
    };

    const bool matched_raw = scan_entries(masks, true);
    if (b_mask && !matched_raw && (flags & FS_ListFiles) != 0)
    {
        xr_vector<xr_string> cp_masks;
        bool converted_any = false;
        cp_masks.reserve(masks.size());
        for (const auto& m : masks)
        {
            bool has_high = false;
            for (char ch : m)
            {
                if (static_cast<unsigned char>(ch) >= 0x80u)
                {
                    has_high = true;
                    break;
                }
            }
            if (has_high)
            {
                xr_string cp_mask = xray::vfs::FromPosixPath(m.c_str());
                if (!cp_mask.empty() && cp_mask != m)
                {
                    cp_masks.push_back(std::move(cp_mask));
                    converted_any = true;
                    continue;
                }
            }
            cp_masks.push_back(m);
        }
        if (converted_any)
            scan_entries(cp_masks, false);
    }
    return dest.size();
}

void CLocatorAPI::check_cached_files(pstr fname, const size_t& fname_size, const file& desc, pcstr& source_name,
                                     string_path& source_name_buf)
{
    if (m_paths.size() <= 1)
        return;

    if (!path_exist("$server_root$"))
        return;

    pcstr path_base = get_path("$server_root$")->m_Path;
    size_t len_base = xr_strlen(path_base);
    pcstr path_file = fname;
    const size_t len_file = xr_strlen(path_file);
    if (len_file <= len_base)
        return;

    if (len_base == 1 && *path_base == _DELIMITER)
        len_base = 0;

    if (0 != memcmp(path_base, fname, len_base))
        return;

    bool bCopy = false;

    string_path fname_in_cache;
    update_path(fname_in_cache, "$cache$", path_file + len_base);
    check_pathes();
    bool cache_found = false;
    u32 cache_size_real = 0;
    u32 cache_modif = 0;
    {
        std::lock_guard<std::recursive_mutex> guard(m_files_lock);
        files_it fit = file_find_it(fname_in_cache);
        if (fit != m_files.end())
        {
            cache_found = true;
            cache_size_real = fit->size_real;
            cache_modif = fit->modif;
        }
    }
    if (cache_found)
    {
        // use
        if (cache_size_real == desc.size_real && cache_modif == desc.modif)
        {
            // use
        }
        else
        {
            // copy & use
            Msg("copy: db[%X],cache[%X] - '%s', ", desc.modif, cache_modif, fname);
            bCopy = true;
        }
    }
    else
    {
        // copy & use
        bCopy = true;
    }

    // copy if need
    if (bCopy)
    {
        IReader* _src;
        if (desc.size_real < 256 * 1024)
            _src = xr_new<CFileReader>(fname);
        else
            _src = xr_new<CVirtualFileReader>(fname);
        IWriter* _dst = xr_new<CFileWriter>(fname_in_cache, false);
        _dst->w(_src->pointer(), _src->length());
        xr_delete(_dst);
        xr_delete(_src);
        set_file_age(fname_in_cache, desc.modif);
        Register(fname_in_cache, VFS_STANDARD_FILE, 0, 0, desc.size_real, desc.size_real, desc.modif);
    }

    // Use
    xr_strcpy(source_name_buf, sizeof(source_name_buf), fname);
    source_name = &source_name_buf[0];
    xr_strcpy(fname, fname_size, fname_in_cache);
}

void CLocatorAPI::file_from_cache_impl(IReader*& R, pstr fname, const file& desc)
{
    if (desc.size_real < 16 * 1024)
    {
        R = xr_new<CFileReader>(fname);
        return;
    }

    R = xr_new<CVirtualFileReader>(fname);
}

void CLocatorAPI::file_from_cache_impl(CStreamReader*& R, pstr fname, const file& desc)
{
    CFileStreamReader* r = xr_new<CFileStreamReader>();
    r->construct(fname, BIG_FILE_READER_WINDOW_SIZE);
    R = r;
}

template <typename T>
void CLocatorAPI::file_from_cache(T*& R, pstr fname, const size_t& fname_size, const file& desc, pcstr& source_name,
                                  [[maybe_unused]] string_path& source_name_buf)
{
#ifdef DEBUG
    if (m_Flags.is(flCacheFiles))
        check_cached_files(fname, fname_size, desc, source_name, source_name_buf);
#endif // DEBUG

    file_from_cache_impl(R, fname, desc);
}

void CLocatorAPI::file_from_archive(IReader*& R, pcstr fname, const file& desc)
{
    // Archived one
    archive& A = m_archives[desc.vfs];
    size_t start = desc.ptr / dwAllocGranularity * dwAllocGranularity;
    size_t end = (desc.ptr + desc.size_compressed) / dwAllocGranularity;
    if ((desc.ptr + desc.size_compressed) % dwAllocGranularity)
        end += 1;
    end *= dwAllocGranularity;
    if (end > A.size)
        end = A.size;
    const size_t sz = end - start;
#if defined(XR_PLATFORM_POSIX)
    u8* ptr = (u8*)::mmap(NULL, sz, PROT_READ, MAP_SHARED, A.hSrcFile, start);
    VERIFY3(ptr && ptr != MAP_FAILED, "cannot create file mapping on file", fname);
#else
#error Select or add implementation for your platform
#endif

    string1024 temp;
    xr_sprintf(temp, sizeof temp, "%s:%s", A.path.c_str(), fname);

#ifdef FS_DEBUG
    register_file_mapping(ptr, sz, temp);
#endif // DEBUG

    size_t ptr_offs = desc.ptr - start;
    if (desc.size_real == desc.size_compressed)
    {
        R = xr_new<CPackReader>(ptr, ptr + ptr_offs, desc.size_real);
        return;
    }

    // Compressed
    u8* dest = xr_alloc<u8>(desc.size_real);
    rtc_decompress(dest, desc.size_real, ptr + ptr_offs, desc.size_compressed);
    R = xr_new<CTempReader>(dest, desc.size_real, 0);
#if defined(XR_PLATFORM_POSIX)
    ::munmap(ptr, sz);
#else
#error Select or add implementation for your platform
#endif

#ifdef FS_DEBUG
    unregister_file_mapping(ptr, sz);
#endif // DEBUG
}

void CLocatorAPI::file_from_archive(CStreamReader*& R, pcstr fname, const file& desc)
{
    archive& A = m_archives[desc.vfs];
    R_ASSERT2(
        desc.size_compressed == desc.size_real,
        make_string("cannot use stream reading for compressed data %s, do not compress data to be streamed", fname));

    R = xr_new<CStreamReader>();
#if defined(XR_PLATFORM_POSIX)
    R->construct(A.hSrcFile, desc.ptr, desc.size_compressed, A.size, BIG_FILE_READER_WINDOW_SIZE);
#else
#error Select or add implementation for your platform
#endif
}

void CLocatorAPI::copy_file_to_build(IWriter* W, IReader* r)
{
    W->w(r->pointer(), r->length());
}
void CLocatorAPI::copy_file_to_build(IWriter* W, CStreamReader* r)
{
    const size_t buffer_size = r->length();
    u8* buffer = xr_alloc<u8>(buffer_size);
    r->r(buffer, buffer_size);
    W->w(buffer, buffer_size);
    xr_free(buffer);
    r->seek(0);
}

template <typename T> void CLocatorAPI::copy_file_to_build(T*& r, pcstr source_name)
{
    string_path cpy_name;
    string_path e_cpy_name;
    FS_Path* P;
    // if (!(source_name==strstr(source_name,(P=get_path("$server_root$"))->m_Path)||
    // source_name==strstr(source_name,(P=get_path("$server_data_root$"))->m_Path)))
    // return;

    string_path fs_root;
    update_path(fs_root, "$fs_root$", "");
    pcstr const position = strstr(source_name, fs_root);
    if (position == source_name)
        update_path(cpy_name, "$build_copy$", source_name + xr_strlen(fs_root));
    else
        update_path(cpy_name, "$build_copy$", source_name);

    IWriter* W = w_open(cpy_name);
    if (!W)
    {
        Log("!Can't build:", source_name);
        return;
    }

    copy_file_to_build(W, r);
    w_close(W);
    set_file_age(cpy_name, get_file_age(source_name));
    if (!m_Flags.is(flEBuildCopy))
        return;

    pcstr ext = strext(cpy_name);
    if (!ext)
        return;

    IReader* R = nullptr;
    if (0 == xr_strcmp(ext, ".dds"))
    {
        P = get_path("$game_textures$");
        update_path(e_cpy_name, "$textures$", source_name + xr_strlen(P->m_Path));
        // tga
        *strext(e_cpy_name) = 0;
        xr_strcat(e_cpy_name, ".tga");
        r_close(R = r_open(e_cpy_name));
        // thm
        *strext(e_cpy_name) = 0;
        xr_strcat(e_cpy_name, ".thm");
        r_close(R = r_open(e_cpy_name));
        return;
    }

    if (0 == xr_strcmp(ext, ".ogg"))
    {
        P = get_path("$game_sounds$");
        update_path(e_cpy_name, "$sounds$", source_name + xr_strlen(P->m_Path));
        // wav
        *strext(e_cpy_name) = 0;
        xr_strcat(e_cpy_name, ".wav");
        r_close(R = r_open(e_cpy_name));
        // thm
        *strext(e_cpy_name) = 0;
        xr_strcat(e_cpy_name, ".thm");
        r_close(R = r_open(e_cpy_name));
        return;
    }

    if (0 == xr_strcmp(ext, ".object"))
    {
        xr_strcpy(e_cpy_name, sizeof e_cpy_name, source_name);
        // object thm
        *strext(e_cpy_name) = 0;
        xr_strcat(e_cpy_name, ".thm");
        R = r_open(e_cpy_name);
        if (R)
            r_close(R);
    }
}

bool CLocatorAPI::check_for_file(pcstr path, pcstr _fname, string_path& fname, file& desc)
{
    check_pathes();

    // correct path
    xr_strcpy(fname, _fname);
    xr_fs_strlwr(fname);

    if (path && path[0])
        update_path(fname, path, fname);
    restore_path_separators(fname);

    // Search entry
    {
        std::lock_guard<std::recursive_mutex> guard(m_files_lock);
        file desc_f;
        desc_f.name = fname;
        files_it I = m_files.find(desc_f);
        if (I != m_files.end())
        {
            desc = *I;
            return true;
        }
    }

    struct stat buffer{};
    if (xray::vfs::PosixStat(fname, &buffer) == -1)
        return false;

    std::lock_guard<std::recursive_mutex> guard(m_files_lock);
    const file* extFile = Register(fname, size_t(-1), 0, 0, buffer.st_size, buffer.st_size, u32(buffer.st_mtime));
    if (!extFile)
        return false;
    desc = *extFile;
    return true;
}

template <typename T> T* CLocatorAPI::r_open_impl(pcstr path, pcstr _fname)
{
    T* R = nullptr;
    string_path fname;
    string_path source_name_buf{};
    file desc{};
    pcstr source_name = &fname[0];

    if (!check_for_file(path, _fname, fname, desc))
        return nullptr;

    // OK, analyse
    if (VFS_STANDARD_FILE == desc.vfs)
        file_from_cache(R, fname, sizeof fname, desc, source_name, source_name_buf);
    else
        file_from_archive(R, fname, desc);

#ifdef DEBUG
    if (R && m_Flags.is(flBuildCopy | flReady))
        copy_file_to_build(R, source_name);
#endif // DEBUG

    if (m_Flags.test(flDumpFileActivity))
        _register_open_file(R, fname);

    return (R);
}

CStreamReader* CLocatorAPI::rs_open(pcstr path, pcstr _fname)
{
    return r_open_impl<CStreamReader>(path, _fname);
}
IReader* CLocatorAPI::r_open(pcstr path, pcstr _fname)
{
    return r_open_impl<IReader>(path, _fname);
}
void CLocatorAPI::r_close(IReader*& fs)
{
    if (m_Flags.test(flDumpFileActivity))
        _unregister_open_file(fs);

    xr_delete(fs);
}

void CLocatorAPI::r_close(CStreamReader*& fs)
{
    if (!fs)
        return;

    if (m_Flags.test(flDumpFileActivity))
        _unregister_open_file(fs);

    fs->close();
    fs = nullptr;
}

IWriter* CLocatorAPI::w_open(pcstr path, pcstr _fname)
{
    string_path fname;
    xr_strcpy(fname, _fname);
    xr_fs_strlwr(fname); //,".$");

    if (path && path[0])
        update_path(fname, path, fname);
    ClearStaleDiskOverride(fname);
    CFileWriter* W = xr_new<CFileWriter>(fname, false);
#ifdef _EDITOR
    if (!W->valid())
        xr_delete(W);
#endif
    return W;
}

IWriter* CLocatorAPI::w_open_ex(pcstr path, pcstr _fname)
{
    string_path fname;
    xr_strcpy(fname, _fname);
    xr_fs_strlwr(fname); //,".$");

    if (path && path[0])
        update_path(fname, path, fname);
    ClearStaleDiskOverride(fname);
    CFileWriter* W = xr_new<CFileWriter>(fname, true);
#ifdef _EDITOR
    if (!W->valid())
        xr_delete(W);
#endif
    return W;
}

void CLocatorAPI::w_close(IWriter*& S)
{
    if (S)
    {
        R_ASSERT(S->fName.size());
        string_path fname;
        xr_strcpy(fname, sizeof fname, S->fName.c_str());
        bool bReg = S->valid();
        xr_delete(S);

        if (bReg)
        {
            EraseDiskPathOverride(fname);
#if defined(XR_PLATFORM_POSIX)
            struct stat st{};
            if (xray::vfs::PosixStat(fname, &st) == 0)
                Register(fname, VFS_STANDARD_FILE, 0, 0, st.st_size, st.st_size, (u32)st.st_mtime);
#else
#error Select or add implementation for your platform
#endif
        }
    }
}

CLocatorAPI::files_it CLocatorAPI::file_find_it(pcstr fname)
{
    file desc_f;
    string_path file_name;
    VERIFY(xr_strlen(fname) * sizeof(char) < sizeof(file_name));
    xr_strcpy(file_name, sizeof file_name, fname);
    restore_path_separators(file_name);
    desc_f.name = file_name;

    files_it it = m_files.find(desc_f);
    if (it != m_files.end())
        return it;

    bool has_high = false;
    for (pcstr p = fname; *p; ++p)
    {
        if (static_cast<unsigned char>(*p) >= 0x80u)
        {
            has_high = true;
            break;
        }
    }
    if (has_high)
    {
        const xr_string cp_name = xray::vfs::FromPosixPath(fname);
        if (!cp_name.empty() && cp_name != fname && cp_name.size() < sizeof(file_name))
        {
            xr_strcpy(file_name, sizeof(file_name), cp_name.c_str());
            xr_fs_strlwr(file_name);
            restore_path_separators(file_name);
            desc_f.name = file_name;
            return m_files.find(desc_f);
        }
    }
    return it;
}

bool CLocatorAPI::dir_delete(pcstr initial, pcstr nm, bool remove_files)
{
    check_pathes();

    string_path fpath;
    if (initial && initial[0])
        update_path(fpath, initial, nm);
    else
        xr_strcpy(fpath, sizeof fpath, nm);

    std::lock_guard<std::recursive_mutex> guard(m_files_lock);
    files_set folders;
    files_it I;
    // remove files
    I = file_find_it(fpath);
    if (I != m_files.end())
    {
        size_t base_len = xr_strlen(fpath);
        for (; I != m_files.end();)
        {
            files_it cur_item = I;
            const file& entry = *cur_item;
            I = cur_item;
            ++I;
            if (0 != strncmp(entry.name, fpath, base_len))
                break; // end of list
            const char* end_symbol = entry.name + xr_strlen(entry.name) - 1;
            if (*end_symbol != _DELIMITER)
            {
                // const char* entry_begin = entry.name+base_len;
                if (!remove_files)
                    return false;
                xray::vfs::PosixUnlink(entry.name);
                EraseDiskPathOverride(entry.name);
                auto str = pstr(cur_item->name);
                m_files.erase(cur_item);
                xr_free(str);
            }
            else
            {
                folders.insert(entry);
            }
        }
    }
    // remove folders
    files_set::reverse_iterator r_it = folders.rbegin();
    for (; r_it != folders.rend(); ++r_it)
    {
        const char* end_symbol = r_it->name + xr_strlen(r_it->name) - 1;
        if (*end_symbol == _DELIMITER)
        {
            xray::vfs::PosixRmdir(r_it->name);
            EraseDiskPathOverride(r_it->name);
            auto str = pstr(r_it->name);
            m_files.erase(*r_it);
            xr_free(str);
        }
    }
    return true;
}

void CLocatorAPI::file_delete(pcstr path, pcstr nm)
{
    check_pathes();

    string_path fname;
    if (path && path[0])
        update_path(fname, path, nm);
    else
        xr_strcpy(fname, sizeof fname, nm);

    std::lock_guard<std::recursive_mutex> guard(m_files_lock);
    const files_it I = file_find_it(fname);
    if (I != m_files.end())
    {
        // remove file
        xray::vfs::PosixUnlink(I->name);
        EraseDiskPathOverride(I->name);
        auto str = pstr(I->name);
        xr_free(str);
        m_files.erase(I);
    }
}

void CLocatorAPI::file_copy(pcstr src, pcstr dest)
{
    if (exist(src))
    {
        IReader* S = r_open(src);
        if (S)
        {
            IWriter* D = w_open(dest);
            if (D)
            {
                D->w(S->pointer(), S->length());
                w_close(D);
            }
            r_close(S);
        }
    }
}

void CLocatorAPI::file_rename(pcstr src, pcstr dest, bool overwrite)
{
    check_pathes();

    std::lock_guard<std::recursive_mutex> guard(m_files_lock);
    files_it S = file_find_it(src);
    if (S != m_files.end())
    {
        files_it D = file_find_it(dest);
        if (D != m_files.end())
        {
            if (!overwrite)
                return;
            xray::vfs::PosixUnlink(D->name);
            EraseDiskPathOverride(D->name);
            auto str = pstr(D->name);
            xr_free(str);
            m_files.erase(D);
        }
        else if (overwrite)
        {
            xray::vfs::PosixUnlink(dest);
            EraseDiskPathOverride(dest);
        }

        // physically rename file before erasing S->name / its override entry
        VerifyPath(dest);
        xray::vfs::PosixRename(src, dest);
        EraseDiskPathOverride(S->name);

        file new_desc = *S;
        // remove existing item
        auto str = pstr(S->name);
        xr_free(str);
        m_files.erase(S);
        // insert updated item
        new_desc.name = xr_fs_strlwr(xr_strdup(dest));
        restore_path_separators(const_cast<pstr>(new_desc.name));
        m_files.insert(new_desc);
    }
}

int CLocatorAPI::file_length(pcstr src)
{
    check_pathes();

    {
        std::lock_guard<std::recursive_mutex> guard(m_files_lock);
        files_it it = file_find_it(src);
        if (it != m_files.end())
            return it->size_real;
    }
    struct stat buffer;
    if (xray::vfs::PosixStat(src, &buffer) != -1)
        return buffer.st_size;
    return -1;
}

bool CLocatorAPI::path_exist(pcstr path)
{
    return m_paths.find(path) != m_paths.end();
}

FS_Path* CLocatorAPI::append_path(pcstr path_alias, pcstr root, pcstr add, bool recursive)
{
    VERIFY(root /**&&root[0]**/);
    VERIFY(false == path_exist(path_alias));
    FS_Path* P = xr_new<FS_Path>(root, add, nullptr, nullptr, 0);
    bNoRecurse = !recursive;
    Recurse(P->m_Path);
    m_paths.emplace(xr_strdup(path_alias), P);
    return P;
}

FS_Path* CLocatorAPI::get_path(pcstr path)
{
    const auto P = m_paths.find(path);
    R_ASSERT2(P != m_paths.end(), path);
    return P->second;
}

bool CLocatorAPI::get_path(pcstr path, FS_Path** outPath)
{
    const auto P = m_paths.find(path);

    if (P != m_paths.end())
    {
        if (outPath)
            *outPath = P->second;
        return true;
    }

    return false;
}

pcstr CLocatorAPI::update_path(string_path& dest, pcstr initial, pcstr src, bool crashOnNotFound /*= true*/)
{
    FS_Path* path;
    if (!get_path(initial, &path))
    {
        R_ASSERT3(!crashOnNotFound, "Failed to find FS path", initial);
        return nullptr;
    }

    return path->_update(dest, src);
}
/*
void CLocatorAPI::update_path(xr_string& dest, pcstr initial, pcstr src)
{
    return get_path(initial)->_update(dest,src);
}
}*/

u32 CLocatorAPI::get_file_age(pcstr nm)
{
    check_pathes();

    std::lock_guard<std::recursive_mutex> guard(m_files_lock);
    files_it I = file_find_it(nm);
    return I != m_files.end() ? I->modif : u32(-1);
}

void CLocatorAPI::set_file_age(pcstr nm, u32 age)
{
    check_pathes();

    // set file
    _utimbuf tm;
    tm.actime = age;
    tm.modtime = age;
    int res = xray::vfs::PosixUtime(nm, &tm);
    if (0 != res)
    {
        string1024 error;
        xr_strerror(errno, error, sizeof(error));
        Msg("! Can't set file age: '%s'. Error: '%s'", nm, error);
    }
    else
    {
        // update record
        std::lock_guard<std::recursive_mutex> guard(m_files_lock);
        files_it I = file_find_it(nm);
        if (I != m_files.end())
        {
            file& F = (file&)*I;
            F.modif = age;
        }
    }
}

void CLocatorAPI::rescan_path(pcstr full_path, bool bRecurse)
{
    xr_vector<pstr> removed_names;
    {
        std::lock_guard<std::recursive_mutex> guard(m_files_lock);
        file desc;
        desc.name = full_path;
        // No early return on end(): the path may sort after every indexed file (or be empty in the index)
        // while it has new files on disk. Recurse() is a no-op for a missing directory (glob() fails).
        files_it I = m_files.lower_bound(desc);

        size_t base_len = xr_strlen(full_path);
        for (; I != m_files.end();)
        {
            files_it cur_item = I;
            const file& entry = *cur_item;
            I = cur_item;
            ++I;
            if (0 != strncmp(entry.name, full_path, base_len))
                break; // end of list
            if (entry.vfs != VFS_STANDARD_FILE)
                continue;
            pcstr entry_begin = entry.name + base_len;
            if (!bRecurse && strchr(entry_begin, _DELIMITER))
                continue;
            // erase item
            removed_names.push_back(pstr(cur_item->name));
            m_files.erase(cur_item);
        }
        EraseDiskPathOverridesInDir(full_path, bRecurse);
    }
    for (pstr str : removed_names)
        xr_free(str);
    bNoRecurse = !bRecurse;
    Recurse(full_path);
}

void CLocatorAPI::MarkRescanNeeded() noexcept
{
    m_Flags.set(flNeedRescan, TRUE);
    m_rescan_pending.store(true, std::memory_order_release);
}

void CLocatorAPI::rescan_pathes()
{
    m_rescan_pending.store(false, std::memory_order_release);
    m_Flags.set(flNeedRescan, false);
    for (const auto& it : m_paths)
    {
        FS_Path* P = it.second;
        if (P->m_Flags.is(FS_Path::flNeedRescan))
        {
            rescan_path(P->m_Path, P->m_Flags.is(FS_Path::flRecurse));
            P->m_Flags.set(FS_Path::flNeedRescan, false);
        }
    }
    mount_subdir_overlay("$game_config$", "configs", false);
    mount_subdir_overlay("$game_scripts$", "scripts", false);
}

void CLocatorAPI::lock_rescan()
{
    m_iLockRescan.fetch_add(1, std::memory_order_acq_rel);
}
void CLocatorAPI::unlock_rescan()
{
    const int remaining = m_iLockRescan.fetch_sub(1, std::memory_order_acq_rel) - 1;
    VERIFY(remaining >= 0);
    if (0 == remaining && m_rescan_pending.load(std::memory_order_acquire))
        rescan_pathes();
}

void CLocatorAPI::check_pathes()
{
    if (m_rescan_pending.load(std::memory_order_acquire) && m_iLockRescan.load(std::memory_order_acquire) == 0)
    {
        lock_rescan();
        rescan_pathes();
        unlock_rescan();
    }
}

bool CLocatorAPI::can_write_to_folder(pcstr path)
{
    if (path && path[0])
    {
        string_path temp;
        pcstr fn = "$!#%TEMP%#!$.$$$";
        strconcat(sizeof temp, temp, path, path[xr_strlen(path) - 1] != _DELIMITER ? DELIMITER : "", fn);
        const xr_string os_temp = xray::vfs::ToPosixPath(temp);
        FILE* hf = fopen(os_temp.c_str(), "wb");
        if (hf == nullptr)
            return false;
        fclose(hf);
        ::unlink(os_temp.c_str());
        return true;
    }
    return false;
}

bool CLocatorAPI::can_write_to_alias(pcstr path)
{
    string_path temp;
    update_path(temp, path, "");
    return can_write_to_folder(temp);
}

bool CLocatorAPI::can_modify_file(pcstr fname)
{
    FILE* hf = xray::vfs::PosixFopenModify(fname);
    if (hf)
    {
        fclose(hf);
        return true;
    }
    else
    {
        return false;
    }
}

bool CLocatorAPI::can_modify_file(pcstr path, pcstr name)
{
    string_path temp;
    update_path(temp, path, name);
    return can_modify_file(temp);
}

bool CLocatorAPI::archive_file_header::TryParseArchiveHeader(IReader& reader, archive_file_header& out) noexcept
{
    if (reader.elapsed() < static_cast<intptr_t>(sizeof(u16) + ELEMENTS_SIZE))
        return false;

    const u16 entry_size = reader.r_u16();
    if (entry_size < ELEMENTS_SIZE)
        return false;

    const size_t name_length = static_cast<size_t>(entry_size) - ELEMENTS_SIZE;
    if (name_length >= sizeof(out.name))
        return false;

    if (reader.elapsed() < static_cast<intptr_t>(name_length + ELEMENTS_SIZE))
        return false;

    out.size = entry_size;
    out.size_real = reader.r_u32();
    out.size_compr = reader.r_u32();
    out.crc = reader.r_u32();
    if (name_length > 0)
        reader.r(&out.name, name_length);
    out.name[name_length] = 0;
    out.ptr = reader.r_u32();
    return true;
}

CLocatorAPI::archive_file_header::archive_file_header(IReader& reader)
{
    R_ASSERT2(TryParseArchiveHeader(reader, *this), "Invalid archive file header");
}

CLocatorAPI::archive_file_header::archive_file_header(IWriter& writer, pcstr file_name, u32 real_size,
                                                      u32 compressed_size, u32 crc_sum, u32 pointer)
    : size_real(real_size), size_compr(compressed_size), crc(crc_sum), ptr(pointer)
{
    const size_t file_name_size = (xr_strlen(file_name) + 0) * sizeof(char);
    const size_t buffer_size = file_name_size + ELEMENTS_SIZE;
    VERIFY(buffer_size <= size_t(u16(-1)));
    size = u16(buffer_size);

    writer.w_u16(size);
    writer.w_u32(size_real);
    writer.w_u32(size_compr);
    writer.w_u32(crc);

    writer.w(file_name, file_name_size);
    xr_strcpy(name, file_name);

    writer.w_u32(ptr);
}
