#pragma once

#include "xrCore/xrCore.h"

class CMailSlotMsg
{
private:
    char m_buff[2048];
    u32 m_len;
    int m_pos;

    void Read(void* dst, int sz)
    {
        memcpy(dst, m_buff + m_pos, sz);
        m_pos += sz;
    }

    void Write(const void* src, int sz)
    {
        memcpy(m_buff + m_pos, src, sz);
        m_pos += sz;
        m_len = m_pos;
    }

public:
    CMailSlotMsg() { Reset(); }
    void Reset()
    {
        m_len = 0;
        m_pos = 0;
        memset(m_buff, 0, 2048);
    }

    void SetBuffer(const char* b, int sz)
    {
        Reset();
        memcpy(m_buff, b, sz);
        m_len = sz;
        m_pos = 0;
    }

    void* GetBuffer() { return m_buff; }
    void SetLen(u32 l) { m_len = l; }
    u32 GetLen() const { return m_len; }
    BOOL r_string(char* dst)
    {
        int sz;
        r_int(sz);
        Read(dst, sz + 1);
        return TRUE;
    }

    BOOL w_string(const char* dst)
    {
        size_t sz = strlen(dst);
        w_int((int)sz);
        Write(dst, (int)(sz + 1));
        return TRUE;
    }

    BOOL r_float(float& dst)
    {
        Read(&dst, sizeof(float));
        return TRUE;
    }

    BOOL w_float(const float src)
    {
        Write(&src, sizeof(float));
        return TRUE;
    }

    BOOL r_int(int& dst)
    {
        Read(&dst, sizeof(int));
        return TRUE;
    }

    BOOL w_int(const int src)
    {
        Write(&src, sizeof(int));
        return TRUE;
    }

    BOOL r_buff(void* dst, int sz)
    {
        Read(dst, sz);
        return TRUE;
    }

    BOOL w_buff(void* src, int sz)
    {
        Write(src, sz);
        return TRUE;
    }
};

inline HANDLE CreateMailSlotByName(LPCSTR slotName)
{
    return NULL;
}

inline BOOL CheckExisting(LPCSTR slotName)
{
    return FALSE;
}

inline BOOL SendMailslotMessage(LPCSTR slotName, CMailSlotMsg& msg)
{
    return FALSE;
}

inline BOOL CheckMailslotMessage(HANDLE hSlot, CMailSlotMsg& msg)
{
    return FALSE;
}
