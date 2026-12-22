#pragma once
#ifndef _STD_EXT_internal
#define _STD_EXT_internal

#include <math.h>
#include <float.h>
#include <stdio.h>

#include <string_view>

#include "math/math_funcs_inline.h" // _min, _max, _sqr, _valid, _abs live in L0 `math`
// #include "xr_token.h"

#ifdef abs
#undef abs
#endif

#ifdef _MIN
#undef _MIN
#endif

#ifdef _MAX
#undef _MAX
#endif

#ifdef min
#undef min
#endif

#ifdef max
#undef max
#endif

// string management

// return pointer to ".ext"
IC char* strext(const char* S)
{
    return (char*)strrchr(S, '.');
}
IC size_t xr_strlen(const char* S)
{
    return strlen(S);
}

#ifndef MASTER_GOLD

inline int xr_strcpy(pstr destination, size_t const destination_size, pcstr source)
{
    return strcpy_s(destination, destination_size, source);
}

inline int xr_strcat(pstr destination, size_t const buffer_size, pcstr source)
{
    return strcat_s(destination, buffer_size, source);
}

inline int __cdecl xr_sprintf(pstr destination, size_t const buffer_size, pcstr format_string, ...)
{
    va_list args;
    va_start(args, format_string);
    const int result = vsprintf_s(destination, buffer_size, format_string, args);
    va_end(args);
    return result;
}

template <size_t count> inline int __cdecl xr_sprintf(char (&destination)[count], pcstr format_string, ...)
{
    va_list args;
    va_start(args, format_string);
    const int result = vsprintf_s(destination, count, format_string, args);
    va_end(args);
    return result;
}
#else  // #ifndef MASTER_GOLD

inline int xr_strcpy(pstr destination, size_t const destination_size, pcstr source)
{
    return strncpy_s(destination, destination_size, source, destination_size);
}

inline int xr_strcat(pstr destination, size_t const buffer_size, pcstr source)
{
    size_t const destination_length = xr_strlen(destination);
    pstr i = destination + destination_length;
    pstr const e = destination + buffer_size - 1;
    if (i > e)
        return 0;

    for (pcstr j = source; *j && (i != e); ++i, ++j)
        *i = *j;

    *i = 0;
    return 0;
}

inline int __cdecl xr_sprintf(pstr destination, size_t const buffer_size, pcstr format_string, ...)
{
    va_list args;
    va_start(args, format_string);
    const int result = vsnprintf_s(destination, buffer_size, buffer_size - 1, format_string, args);
    va_end(args);
    return result;
}

template <int count> inline int __cdecl xr_sprintf(char (&destination)[count], pcstr format_string, ...)
{
    va_list args;
    va_start(args, format_string);
    const int result = vsnprintf_s(destination, count, count - 1, format_string, args);
    va_end(args);
    return result;
}
#endif // #ifndef MASTER_GOLD

template <size_t count> inline int xr_strcpy(char (&destination)[count], pcstr source)
{
    return xr_strcpy(destination, count, source);
}

template <size_t count> inline int xr_strcat(char (&destination)[count], pcstr source)
{
    return xr_strcat(destination, count, source);
}

inline void MemFill32(void* dst, u32 value, size_t dstSize)
{
    u32* ptr = static_cast<u32*>(dst);
    u32* end = ptr + dstSize;
    while (ptr != end)
        *ptr++ = value;
}

// source: https://stackoverflow.com/a/46711735
constexpr u32 strhash(const std::string_view data) noexcept
{
    uint32_t hash = 5385;
    for (const auto& e : data)
        hash = ((hash << 5) + hash) + e;
    return hash;
}

constexpr u32 operator""_hash(char const* p, size_t size)
{
    return strhash({p, size});
}

char* timestamp(string64& dest);

extern u32 crc32(const void* P, u32 len);
extern u32 crc32(const void* P, u32 len, u32 starting_crc);
extern u32 path_crc32(const char* path, u32 len); // ignores '/' and '\'

#endif // _STD_EXT_internal
