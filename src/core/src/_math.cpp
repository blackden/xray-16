#include "stdafx.h"

#include <chrono>
#include <thread>

// `Fidentity` and `Random` are defined in math/src/xrMiscMath.cpp;
// _initialize_cpu() below seeds `Random` and fills `Fidentity`.

// CPU feature detection and timers without SDL (L0, M2.4 #26):
// compiler builtins (they also check OS AVX state support, as SDL did) and
// std::chrono::steady_clock (ns ticks, same frequency SDL used on Linux).
namespace
{
#if defined(XR_ARCHITECTURE_X64)
#define XR_HAS_X86_FEATURE(name) (__builtin_cpu_init(), __builtin_cpu_supports(name) != 0)
#else
#define XR_HAS_X86_FEATURE(name) false
#endif

#if defined(XR_ARCHITECTURE_ARM64)
constexpr bool has_neon = true; // mandatory on AArch64
#else
constexpr bool has_neon = false;
#endif

using steady = std::chrono::steady_clock;

// First call fixes the origin (SDL_GetTicks counted from SDL init); safe in static init.
steady::time_point ticks_origin()
{
    static const steady::time_point origin = steady::now();
    return origin;
}
} // namespace

namespace CPU
{
bool HasSSE = XR_HAS_X86_FEATURE("sse");
bool HasSSE2 = XR_HAS_X86_FEATURE("sse2");
bool HasSSE42 = XR_HAS_X86_FEATURE("sse4.2");

bool HasAVX = XR_HAS_X86_FEATURE("avx");

bool HasAVX2 = XR_HAS_X86_FEATURE("avx2");

bool HasAVX512F = XR_HAS_X86_FEATURE("avx512f");

u64 qpc_freq = 1000000000; // QPC() returns nanoseconds

std::atomic<u32> qpc_counter{0u};

u64 QPC() noexcept
{
    const u64 _dest =
        u64(std::chrono::duration_cast<std::chrono::nanoseconds>(steady::now().time_since_epoch()).count());
    qpc_counter.fetch_add(1u, std::memory_order_relaxed);
    return _dest;
}

u32 GetTicks()
{
    return u32(std::chrono::duration_cast<std::chrono::milliseconds>(steady::now() - ticks_origin()).count());
}
} // namespace CPU

//------------------------------------------------------------------------------------
void _initialize_cpu()
{
    ZoneScoped;

    // General CPU identification
    string256 features{};

    const auto listFeature = [&](pcstr featureName, bool hasFeature)
    {
        if (hasFeature)
        {
            if (!features[0])
                xr_strcpy(features, featureName);
            else
            {
                xr_strcat(features, ", ");
                xr_strcat(features, featureName);
            }
        }
    };

    // x86
    listFeature("RDTSC", XR_HAS_X86_FEATURE("sse2")); // every x86-64 CPU has RDTSC
    listFeature("MMX", XR_HAS_X86_FEATURE("mmx"));
    listFeature("SSE", CPU::HasSSE);
    listFeature("SSE2", CPU::HasSSE2);
    listFeature("SSE3", XR_HAS_X86_FEATURE("sse3"));
    listFeature("SSE41", XR_HAS_X86_FEATURE("sse4.1"));
    listFeature("SSE42", CPU::HasSSE42);
    listFeature("AVX", CPU::HasAVX);
    listFeature("AVX2", CPU::HasAVX2);
    listFeature("AVX512F", CPU::HasAVX512F);

    // Other architectures
    listFeature("NEON", has_neon);

    Msg("* CPU features: %s", features);
    Msg("* CPU threads: %d", std::thread::hardware_concurrency());

    Log("");
    Fidentity.identity(); // Identity matrix
    Random.seed(u32(CPU::QPC() % (s64(1) << s32(32))));

    pvInitializeStatics(); // Lookup table for compressed normals

    _initialize_cpu_thread();
}

// per-thread initialization
#if defined(XR_ARCHITECTURE_ARM64)
#define _MM_SET_FLUSH_ZERO_MODE(mode)
#define _MM_SET_DENORMALS_ZERO_MODE(mode)
#else
#include <xmmintrin.h>
#endif

static BOOL _denormals_are_zero_supported = TRUE;
extern void __cdecl _terminate();

void _initialize_cpu_thread()
{
    xrDebug::OnThreadSpawn();

    if (CPU::HasSSE)
    {
        //_mm_setcsr ( _mm_getcsr() | (_MM_FLUSH_ZERO_ON+_MM_DENORMALS_ZERO_ON) );
        _MM_SET_FLUSH_ZERO_MODE(_MM_FLUSH_ZERO_ON);
        if (_denormals_are_zero_supported)
        {
            try
            {
                _MM_SET_DENORMALS_ZERO_MODE(_MM_DENORMALS_ZERO_ON);
            }
            catch (...)
            {
                _denormals_are_zero_supported = FALSE;
            }
        }
    }
}
