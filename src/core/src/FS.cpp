#include "stdafx.h"
#pragma hdrstop

#include "VfsAccess.h"
#include "core/lzhuf.h"
#include "core/FS_impl.h"

//////////////////////////////////////////////////////////////////////
// Construction/Destruction
//////////////////////////////////////////////////////////////////////
//---------------------------------------------------
// memory
CMemoryWriter::~CMemoryWriter()
{
    xr_free(data);
}
void CMemoryWriter::w(const void* ptr, size_t count)
{
    if (position + count > mem_size)
    {
        // reallocate
        if (mem_size == 0)
            mem_size = 128;
        while (mem_size <= (position + count))
            mem_size *= 2;
        if (0 == data)
            data = (u8*)xr_malloc(mem_size);
        else
            data = (u8*)xr_realloc(data, mem_size);
    }
    CopyMemory(data + position, ptr, count);
    position += count;
    if (position > file_size)
        file_size = position;
}

// static const u32 mb_sz = 0x1000000;
bool CMemoryWriter::save_to(pcstr fn) const
{
    IWriter* F = core::vfs_access::w_open(fn);
    if (F)
    {
        F->w(pointer(), size());
        core::vfs_access::w_close(F);
        return true;
    }
    return false;
}

void IWriter::open_chunk(u32 type)
{
    w_u32(type);
    chunk_pos.push(tell());
    w_u32(0); // the place for 'size'
}
void IWriter::close_chunk()
{
    VERIFY(!chunk_pos.empty());

    const size_t pos = tell();
    seek(chunk_pos.top());
    w_u32(pos - chunk_pos.top() - 4);
    seek(pos);
    chunk_pos.pop();
}
size_t IWriter::chunk_size()
{
    if (chunk_pos.empty())
        return 0;
    return tell() - chunk_pos.top() - 4;
}

void IWriter::w_compressed(void* ptr, size_t count)
{
    u8* dest = 0;
    size_t dest_sz = 0;
    _compressLZ(&dest, &dest_sz, ptr, count);

    // if (g_dummy_stuff)
    // g_dummy_stuff (dest,dest_sz,dest);

    if (dest && dest_sz)
        w(dest, dest_sz);
    xr_free(dest);
}

void IWriter::w_chunk(u32 type, void* data, size_t size)
{
    open_chunk(type);
    if (type & CFS_CompressMark)
        w_compressed(data, size);
    else
        w(data, size);
    close_chunk();
}
void IWriter::w_sdir(const Fvector& D)
{
    Fvector C;
    float mag = D.magnitude();
    if (mag > EPS_S)
    {
        C.div(D, mag);
    }
    else
    {
        C.set(0, 0, 1);
        mag = 0;
    }
    w_dir(C);
    w_float(mag);
}
// XXX: reimplement to prevent buffer overflows
void IWriter::w_printf(const char* format, ...)
{
    va_list args;
    va_start(args, format);
    VPrintf(format, args);
    va_end(args);
}

void IWriter::VPrintf(const char* format, va_list args)
{
    char buf[1024];
    std::vsnprintf(buf, sizeof(buf), format, args);
    w(buf, xr_strlen(buf));
}

//---------------------------------------------------
// base stream
IReader* IReader::open_chunk(u32 ID)
{
    bool bCompressed;

    const size_t dwSize = find_chunk(ID, &bCompressed);
    if (dwSize != 0)
    {
        if (bCompressed)
        {
            u8* dest;
            size_t dest_sz;
            _decompressLZ(&dest, &dest_sz, pointer(), dwSize);
            return xr_new<CTempReader>(dest, dest_sz, tell() + dwSize);
        }
        else
        {
            return xr_new<IReader>(pointer(), dwSize, tell() + dwSize);
        }
    }
    else
        return 0;
};
void IReader::close()
{
    IReader* self = this;
    xr_delete(self);
}

#ifdef TESTING_IREADER
IReaderTestPolicy::~IReaderTestPolicy()
{
    xr_delete(m_test);
};
#endif // TESTING_IREADER

#ifdef FIND_CHUNK_BENCHMARK_ENABLE
find_chunk_counter g_find_chunk_counter;
#endif // FIND_CHUNK_BENCHMARK_ENABLE

size_t IReader::find_chunk(u32 ID, bool* bCompressed)
{
    return inherited::find_chunk(ID, bCompressed);
}
IReader* IReader::open_chunk_iterator(u32& ID, IReader* _prev)
{
    if (0 == _prev)
    {
        // first
        rewind();
    }
    else
    {
        // next
        seek(_prev->iterpos);
        _prev->close();
    }

    // open
    if (elapsed() < 8)
        return NULL;
    ID = r_u32();
    const size_t _size = r_u32();
    if (ID & CFS_CompressMark)
    {
        // compressed
        u8* dest;
        size_t dest_sz;
        _decompressLZ(&dest, &dest_sz, pointer(), _size);
        return xr_new<CTempReader>(dest, dest_sz, tell() + _size);
    }
    else
    {
        // normal
        return xr_new<IReader>(pointer(), _size, tell() + _size);
    }
}

void IReader::r(void* p, size_t cnt)
{
    VERIFY(Pos + cnt <= Size);
    CopyMemory(p, pointer(), cnt);
    advance(cnt);
};

IC bool is_term(char a)
{
    return (a == 13) || (a == 10);
};
IC size_t IReader::advance_term_string()
{
    size_t sz = 0;
    char* src = (char*)data;
    while (!eof())
    {
        Pos++;
        sz++;
        if (!eof() && is_term(src[Pos]))
        {
            while (!eof() && is_term(src[Pos]))
                Pos++;
            break;
        }
    }
    return sz;
}
void IReader::r_string(char* dest, size_t tgt_sz)
{
    char* src = (char*)data + Pos;
    size_t sz = advance_term_string();
    R_ASSERT2(sz < (tgt_sz - 1), "Dest string less than needed.");

    strncpy_s(dest, tgt_sz, src, sz);
    dest[sz] = 0;
}
void IReader::r_string(xr_string& dest)
{
    char* src = (char*)data + Pos;
    size_t sz = advance_term_string();
    dest.assign(src, sz);
}
void IReader::r_stringZ(char* dest, size_t tgt_sz)
{
    R_ASSERT2(tgt_sz > 0, "Dest string buffer size must be > 0.");
    const char* src = data;
    size_t copied = 0;
    while (!eof() && src[Pos] != 0)
    {
        R_ASSERT2(copied + 1 < tgt_sz, "Dest string less than needed.");
        dest[copied++] = src[Pos++];
    }
    dest[copied] = 0;
    if (!eof())
        Pos++;
}
void IReader::r_stringZ(shared_str& dest)
{
    dest = (char*)(data + Pos);
    Pos += (dest.size() + 1);
}
void IReader::r_stringZ(xr_string& dest)
{
    dest = (char*)(data + Pos);
    Pos += dest.size() + 1;
};

void IReader::skip_stringZ()
{
    char* src = (char*)data;
    while ((src[Pos] != 0) && (!eof()))
        Pos++;
    Pos++;
};

bool IReader::try_r_string(char* dest, size_t tgt_sz)
{
    char* src = (char*)data + Pos;
    size_t sz = advance_term_string();
    if (sz >= tgt_sz)
        return false;

    strncpy_s(dest, tgt_sz, src, sz);
    dest[sz] = 0;

    return true;
}

//---------------------------------------------------
// temp stream
CTempReader::~CTempReader()
{
    xr_free(data);
};
//---------------------------------------------------
