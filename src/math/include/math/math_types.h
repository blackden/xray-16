#pragma once
// Base scalar types, limits and inline macros for the L0 `math` module.
// Standalone: standard C++ only. `xrCore/xr_types.h` includes this header,
// and the macro block below is token-identical to `Common/Compiler.inl`,
// so including both in any order produces no redefinition diagnostics.

#include <cassert>
#include <cstdint>
#include <limits>

// Debug check for the `math` module. Gated on `DEBUG` (Debug and Mixed
// configurations), like xrCore `VERIFY`, instead of on `NDEBUG`: a config
// without `DEBUG` never aborts, whatever `NDEBUG` says. The disabled branch
// keeps `e` in an unevaluated `sizeof` so variables used only in the check
// do not trigger -Wunused under -Werror.
#ifdef DEBUG
#define XR_MATH_ASSERT(e) assert(e)
#else
#define XR_MATH_ASSERT(e)                                                                                              \
    do                                                                                                                 \
    {                                                                                                                  \
        (void)sizeof(e);                                                                                               \
    } while (0)
#endif

// Type defs
using s8 = std::int8_t;
using u8 = std::uint8_t;

using s16 = std::int16_t;
using u16 = std::uint16_t;

using s32 = std::int32_t;
using u32 = std::uint32_t;

using s64 = std::int64_t;
using u64 = std::uint64_t;

using f32 = float;
using f64 = double;

// Same type as `Common/PlatformLinux.inl` / `PlatformApple.inl` (typedef re-declaration is legal).
using BOOL = std::int32_t;

// Type limits
template <typename T> constexpr auto type_max = std::numeric_limits<T>::max();

template <typename T> constexpr auto type_min = -std::numeric_limits<T>::max();

template <typename T> constexpr auto type_zero = std::numeric_limits<T>::min();

template <typename T> constexpr auto type_epsilon = std::numeric_limits<T>::epsilon();

constexpr int int_max = type_max<int>;
constexpr int int_min = type_min<int>;
constexpr int int_zero = type_zero<int>;

constexpr float flt_max = type_max<float>;
constexpr float flt_min = type_min<float>;
constexpr float flt_zero = type_zero<float>;
constexpr float flt_eps = type_epsilon<float>;

#undef FLT_MAX
#undef FLT_MIN
#define FLT_MAX flt_max
#define FLT_MIN flt_min

constexpr double dbl_max = type_max<double>;
constexpr double dbl_min = type_min<double>;
constexpr double dbl_zero = type_zero<double>;
constexpr double dbl_eps = type_epsilon<double>;

// Inline helpers. Keep token-identical to Common/Compiler.inl.
#ifndef NO_INLINE
#define NO_INLINE __attribute__((noinline))
#endif
#ifndef FORCE_INLINE
#define FORCE_INLINE __attribute__((always_inline)) inline
#endif
#ifndef IC
#define IC inline
#endif
#ifndef ICF
#define ICF FORCE_INLINE
#endif
#ifndef ICN
#define ICN NO_INLINE
#endif
