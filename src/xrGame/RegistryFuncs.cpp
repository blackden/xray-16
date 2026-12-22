#include "StdAfx.h"
#include "RegistryFuncs.h"
#include "xrGameSpy/xrGameSpy_MainDefs.h"

// Registry storage was Windows-only; on POSIX these are no-op stubs.

bool ReadRegistryValue(LPCSTR rKeyName, DWORD rKeyType, void* value)
{
    return true;
};

bool WriteRegistryValue(LPCSTR rKeyName, DWORD rKeyType, const void* value)
{
    return true;
};

bool ReadRegistry_StrValue(LPCSTR rKeyName, char* value)
{
    return true;
}
void WriteRegistry_StrValue(LPCSTR rKeyName, const char* value) {}
void ReadRegistry_DWValue(LPCSTR rKeyName, DWORD& value) {}
void WriteRegistry_DWValue(LPCSTR rKeyName, const DWORD& value) {}
u32 ReadRegistry_BinaryValue(LPCSTR rKeyName, u8* buffer_dest, u32 const buffer_size)
{
    return u32(0);
}

void WriteRegistry_BinaryValue(LPCSTR rKeyName, u8 const* buffer_src, u32 const buffer_size) {}
