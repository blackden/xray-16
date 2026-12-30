#include "stdafx.h"
#include "vfs/stream_reader.h"
#include "core/_std_extensions.h"

#if defined(XR_PLATFORM_POSIX)
#include <sys/mman.h>
#endif

#if defined(XR_PLATFORM_POSIX)
void CStreamReader::construct(int file_mapping_handle, const size_t& start_offset, const size_t& file_size,
                              const size_t& archive_size, const size_t& window_size)
{
    m_file_mapping_handle = file_mapping_handle;
    m_start_offset = start_offset;
    m_file_size = file_size;
    m_archive_size = archive_size;
    m_window_size = std::max(window_size, static_cast<size_t>(FS.dwAllocGranularity));

    map(0);
}
#else
#error Select or add implementation for your platform
#endif

void CStreamReader::destroy()
{
    unmap();
}
void CStreamReader::map(const size_t& new_offset)
{
    VERIFY(new_offset <= m_file_size);
    m_current_offset_from_start = new_offset;

    const size_t granularity = FS.dwAllocGranularity;
    size_t start_offset = m_start_offset + new_offset;
    const size_t pure_start_offset = start_offset;
    start_offset = (start_offset / granularity) * granularity;

    VERIFY(pure_start_offset >= start_offset);
    const size_t pure_end_offset = m_window_size + pure_start_offset;
    size_t end_offset = pure_end_offset / granularity;
    if (pure_end_offset % granularity)
        ++end_offset;

    end_offset *= granularity;
    if (end_offset > m_archive_size)
        end_offset = m_archive_size;

    m_current_window_size = end_offset - start_offset;
    if (m_current_window_size == 0)
    {
        m_current_map_view_of_file = nullptr;
        m_current_pointer = nullptr;
        m_start_pointer = nullptr;
        return;
    }
#if defined(XR_PLATFORM_POSIX)
    m_current_map_view_of_file = static_cast<u8*>(
        ::mmap(NULL, m_current_window_size, PROT_READ, MAP_SHARED, m_file_mapping_handle, start_offset));
    R_ASSERT(m_current_map_view_of_file != MAP_FAILED);
#else
#error Select or add implementation for your platform
#endif
    m_current_pointer = m_current_map_view_of_file;

    const size_t difference = pure_start_offset - start_offset;
    m_current_window_size -= difference;
    m_current_pointer += difference;
    m_start_pointer = m_current_pointer;
}

void CStreamReader::advance(const int& offset)
{
    VERIFY(m_current_pointer >= m_start_pointer);
    VERIFY(size_t(m_current_pointer - m_start_pointer) <= m_current_window_size);
    const int offset_inside_window = int(m_current_pointer - m_start_pointer);
    if (offset_inside_window + offset >= (int)m_current_window_size)
    {
        remap(m_current_offset_from_start + offset_inside_window + offset);
        return;
    }

    if (offset_inside_window + offset < 0)
    {
        remap(m_current_offset_from_start + offset_inside_window + offset);
        return;
    }

    m_current_pointer += offset;
}

void CStreamReader::r(void* _buffer, size_t buffer_size)
{
    if (buffer_size == 0)
        return;

    VERIFY(m_current_pointer >= m_start_pointer);
    VERIFY(size_t(m_current_pointer - m_start_pointer) <= m_current_window_size);

    const size_t offset_inside_window = static_cast<size_t>(m_current_pointer - m_start_pointer);
    const size_t remaining_in_window = m_current_window_size - offset_inside_window;
    if (buffer_size <= remaining_in_window)
    {
        R_ASSERT2(m_current_pointer != nullptr, "CStreamReader::r null window pointer");
        memcpy(_buffer, m_current_pointer, buffer_size);
        m_current_pointer += buffer_size;
        return;
    }

    R_ASSERT2(static_cast<size_t>(elapsed()) >= buffer_size, "CStreamReader::r past EOF");

    u8* buffer = static_cast<u8*>(_buffer);
    size_t elapsed_in_window = remaining_in_window;

    while (buffer_size > 0)
    {
        if (elapsed_in_window == 0 || m_current_pointer == nullptr)
        {
            R_ASSERT2(false, "CStreamReader::r made zero progress");
            break;
        }
        const size_t to_copy = std::min(buffer_size, elapsed_in_window);
        memcpy(buffer, m_current_pointer, to_copy);
        buffer += to_copy;
        buffer_size -= to_copy;
        advance(static_cast<int>(to_copy));
        if (buffer_size == 0)
            break;
        elapsed_in_window = m_current_window_size - static_cast<size_t>(m_current_pointer - m_start_pointer);
    }
}

CStreamReader* CStreamReader::open_chunk(const size_t& chunk_id)
{
    bool compressed;
    const auto size = find_chunk(chunk_id, &compressed);
    if (!size)
        return nullptr;

    R_ASSERT2(!compressed, "cannot use CStreamReader on compressed chunks");
    CStreamReader* result = xr_new<CStreamReader>();
    result->construct(file_mapping_handle(), m_start_offset + tell(), size, m_archive_size, m_window_size);
    return (result);
}

#include "core/FS_impl.h"
u32 CStreamReader::find_chunk(u32 ID, bool* bCompressed)
{
    return inherited::find_chunk(ID, bCompressed);
}
void CStreamReader::r_stringZ(shared_str& dest)
{
    char* dest_str = nullptr;
    size_t current_str_size = 0;
    for (;;)
    {
        u8* end_ptr = m_start_pointer + m_current_window_size;
        u8* end_str = m_current_pointer;
        bool found_null = false;
        while (end_str < end_ptr)
        {
            if (*end_str == 0)
            {
                found_null = true;
                break;
            }
            ++end_str;
        }
        if (found_null && !dest_str)
        {
            dest = reinterpret_cast<char*>(m_current_pointer);
            m_current_pointer = end_str + 1;
            return;
        }
        if (!dest_str)
            dest_str = static_cast<char*>(xr_alloca(4096));

        if (found_null)
        {
            const size_t tail_bytes = static_cast<size_t>(end_str - m_current_pointer) + 1;
            R_ASSERT(current_str_size + tail_bytes <= 4096);
            CopyMemory(dest_str + current_str_size, m_current_pointer, tail_bytes);
            m_current_pointer = end_str + 1;
            dest = dest_str;
            return;
        }

        const size_t current_chunk_size = static_cast<size_t>(end_ptr - m_current_pointer);
        R_ASSERT(current_str_size + current_chunk_size < 4096);
        if (current_chunk_size > 0)
        {
            CopyMemory(dest_str + current_str_size, m_current_pointer, current_chunk_size);
            current_str_size += current_chunk_size;
        }
        if (elapsed() <= static_cast<intptr_t>(current_chunk_size))
        {
            dest_str[current_str_size] = 0;
            m_current_pointer = end_ptr;
            dest = dest_str;
            return;
        }
        remap(m_current_offset_from_start + static_cast<size_t>(end_ptr - m_start_pointer));
        VERIFY(m_current_pointer == m_start_pointer);
    }
}
