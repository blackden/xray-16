#include "stdafx.h"
#include "vfs/file_stream_reader.h"

#if defined(XR_PLATFORM_POSIX)
#include <fcntl.h>
#endif

void CFileStreamReader::construct(pcstr file_name, const size_t& window_size)
{
#if defined(XR_PLATFORM_POSIX)
    pstr conv_fn = xr_strdup(file_name);
    convert_path_separators(conv_fn);
    m_file_handle = ::open(conv_fn, O_RDONLY);
    xr_free(conv_fn);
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
