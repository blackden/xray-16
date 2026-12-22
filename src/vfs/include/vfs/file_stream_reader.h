#ifndef FILE_STREAM_READER_H
#define FILE_STREAM_READER_H

#include "vfs/stream_reader.h"

class CFileStreamReader : public CStreamReader
{
    using inherited = CStreamReader;

private:
#if defined(XR_PLATFORM_POSIX)
    int m_file_handle;
#else
#error Select or add implementation for your platform
#endif

public:
    using inherited::construct;
    virtual void construct(pcstr file_name, const size_t& window_size);
    void destroy() override;
};

#endif // FILE_STREAM_READER_H
