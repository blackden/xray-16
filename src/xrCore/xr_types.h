#pragma once

#include <cstddef>

// s8..u64, f32/f64, BOOL, type limits, flt_*/dbl_* and IC/ICF/ICN live in L0 `math`.
#include "math/math_types.h"

using pstr = char*;
using pcstr = const char*;
using cpstr = char* const;
using cpcstr = const char* const;

#if defined(XR_PLATFORM_POSIX)
constexpr size_t max_path = PATH_MAX;
#else
#error Define here lenght of the file paths strings for your platform
#endif

using string16 = char[16];
using string32 = char[32];
using string64 = char[64];
using string128 = char[128];
using string256 = char[256];
using string512 = char[512];
using string1024 = char[1024];
using string2048 = char[2048];
using string4096 = char[4096];

using string_path = char[2 * max_path];
