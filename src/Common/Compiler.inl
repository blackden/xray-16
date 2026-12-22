#define NO_INLINE __attribute__((noinline))
#define FORCE_INLINE __attribute__((always_inline)) inline
#define ALIGN(a) __attribute__((aligned(a)))

// Debugger trap implementation
#if defined(XR_ARCHITECTURE_X64)
#define DEBUG_BREAK                                                                                                    \
    do                                                                                                                 \
    {                                                                                                                  \
        __asm__ volatile("int $3");                                                                                    \
    } while (0)
#elif defined(XR_ARCHITECTURE_ARM64)
#define DEBUG_BREAK                                                                                                    \
    do                                                                                                                 \
    {                                                                                                                  \
        __asm__ volatile(".inst 0xd4200000");                                                                          \
    } while (0)
#endif

// XXX: remove IC/ICF/ICN
#define IC inline
#define ICF FORCE_INLINE
#define ICN NO_INLINE

#define UNUSED(...) (void)(__VA_ARGS__)

#define XR_ASSUME(expr)                                                                                                \
    if (expr)                                                                                                          \
    {                                                                                                                  \
    }                                                                                                                  \
    else                                                                                                               \
        __builtin_unreachable()

#define XR_EXPORT __attribute__((visibility("default")))
#define XR_IMPORT __attribute__((visibility("default")))

#define XR_NOVTABLE

#ifdef __cpp_exceptions
#define XR_NOEXCEPT noexcept
#define XR_NOEXCEPT_OP(x) noexcept(x)
#else
#define XR_NOEXCEPT throw()
#define XR_NOEXCEPT_OP(x)
#endif

#if !defined(DEBUG) && (defined(_DEBUG) || defined(MIXED))
#define DEBUG
#endif

// We use xr_* instead of defining e.g. strupr => _strupr, since the macro definition could
// come before the std. header file declaring it, and thereby renaming that one too.
#define xr_alloca alloca
#define xr_strupr strupr
#define xr_strlwr strlwr
#define xr_stricmp stricmp
#define xr_strcmpi strcmpi
#define xr_itoa itoa
