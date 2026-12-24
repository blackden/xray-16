#include "stdafx.h"
#include "vfs/file_stream_reader.h"
#include "PosixPath.hpp"

#if defined(XR_PLATFORM_POSIX)
#include <fcntl.h>
#endif

void CFileStreamReader::construct(pcstr file_name, const size_t& window_size)
{
#if defined(XR_PLATFORM_POSIX)
    m_file_handle = xray::vfs::PosixOpenRead(file_name);
    VERIFY(m_file_handle != -1);
    struct stat file_info;
    ::fstat(m_file_handle, &file_info);
    size_t file_size = (size_t)file_info.st_size;
    inherited::construct(m_file_handle, 0, file_size, file_size, window_size);
#else
#error Select or add implementation for your platform
#endif
}

void CFileStreamReader::destroy()
{
#if defined(XR_PLATFORM_POSIX)
    inherited::destroy();
    ::close(m_file_handle);
    m_file_handle = -1;
#else
#error Select or add implementation for your platform
#endif
}
