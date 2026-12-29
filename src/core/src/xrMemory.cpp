#include "stdafx.h"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// Same names SDL_GetPlatform() reported (no SDL in L0, M2.4 #26).
#if defined(XR_PLATFORM_APPLE)
#define XR_PLATFORM_NAME "macOS"
#include <sys/sysctl.h>
#elif defined(XR_PLATFORM_LINUX)
#define XR_PLATFORM_NAME "Linux"
#else
#define XR_PLATFORM_NAME "Unknown"
#endif

#if defined(XR_PLATFORM_LINUX)
#include <sys/sysinfo.h>
#include <sys/time.h>
#include <sys/resource.h>
#endif

// On other platforms these options are controlled by CMake

#if defined(USE_MIMALLOC)
#include "mimalloc.h"

static_assert(xrMemory::SMALL_SIZE_MAX <= MI_SMALL_SIZE_MAX, "Please, adjust SMALL_SIZE_ALLOC_MAX");

#define xr_internal_malloc(size) mi_malloc(size)
#define xr_internal_malloc_aligned(size, alignment) mi_malloc_aligned(size, alignment)
#define xr_internal_malloc_nothrow(size) mi_malloc(size)
#define xr_internal_malloc_nothrow_aligned(size, alignment) mi_malloc_aligned(size, alignment)
#define xr_internal_small_alloc(size) mi_malloc_small(size)
#define xr_internal_small_free(ptr) mi_free(ptr)

#define xr_internal_realloc(ptr, size) mi_realloc(ptr, size)
#define xr_internal_realloc_aligned(ptr, size, alignment) mi_realloc_aligned(ptr, size, alignment)

#define xr_internal_free(ptr) mi_free(ptr)
#define xr_internal_free_size(ptr, size) mi_free_size(ptr, size)
#define xr_internal_free_aligned(ptr, alignment) mi_free_aligned(ptr, alignment)
#define xr_internal_free_size_aligned(ptr, size, alignment) mi_free_size_aligned(ptr, size, alignment)
#elif defined(USE_XR_ALIGNED_MALLOC)
#include "core/Memory/xrMemory_align.h"

#define xr_internal_malloc(size) malloc(size)
#define xr_internal_malloc_aligned(size, alignment) xr_aligned_malloc(size, alignment)
#define xr_internal_malloc_nothrow(size) xr_malloc(size)
#define xr_internal_malloc_nothrow_aligned(size, alignment) mi_malloc_aligned(size, alignment)
#define xr_internal_small_alloc(size) xr_aligned_malloc(size)
#define xr_internal_small_free(ptr) xr_aligned_free(ptr)

#define xr_internal_realloc(ptr, size) xr_aligned_realloc(ptr, size)
#define xr_internal_realloc_aligned(ptr, size, alignment) xr_aligned_realloc(ptr, size, alignment)

#define xr_internal_free(ptr) xr_aligned_free(ptr)
#define xr_internal_free_size(ptr, size) xr_aligned_free(ptr)
#define xr_internal_free_aligned(ptr, alignment) xr_aligned_free(ptr)
#define xr_internal_free_size_aligned(ptr, size, alignment) xr_aligned_free(ptr)
#elif defined(USE_PURE_ALLOC)
#if defined(XR_PLATFORM_APPLE)
#include <malloc/malloc.h>
#else
#include <malloc.h>
#endif

// Additional bytes of memory to hide memory problems on Release
// But for Debug or any sanitizer / fuzzer build we must not pad allocations,
// otherwise 1..8B overflows are masked.
#if defined(__has_feature)
#define XR_HAS_ASAN __has_feature(address_sanitizer)
#define XR_HAS_TSAN __has_feature(thread_sanitizer)
#define XR_HAS_UBSAN __has_feature(undefined_behavior_sanitizer)
#else
#define XR_HAS_ASAN 0
#define XR_HAS_TSAN 0
#define XR_HAS_UBSAN 0
#endif

#if defined(NDEBUG) && !defined(XRAY_USE_ASAN) && !defined(XRAY_USE_UBSAN_OPT) && !defined(XRAY_USE_TSAN) &&           \
    !defined(XRAY_USE_FUZZER) && !defined(__SANITIZE_ADDRESS__) && !defined(__SANITIZE_THREAD__) && !XR_HAS_ASAN &&    \
    !XR_HAS_TSAN && !XR_HAS_UBSAN
constexpr size_t xr_reserved_tail = 8;
#else
constexpr size_t xr_reserved_tail = 0;
#endif

#undef XR_HAS_ASAN
#undef XR_HAS_TSAN
#undef XR_HAS_UBSAN

inline void* xr_pure_malloc_aligned(size_t size, size_t alignment) noexcept
{
    const size_t total = size + xr_reserved_tail;
    const size_t alloc_size = total > 0 ? total : 1;
    if (alignment <= alignof(std::max_align_t))
        return std::malloc(alloc_size);
    size_t effective = std::bit_ceil(alignment);
    if (effective < sizeof(void*))
        effective = sizeof(void*);
    void* ptr = nullptr;
    if (posix_memalign(&ptr, effective, alloc_size) != 0)
        return nullptr;
    return ptr;
}

inline void* xr_pure_realloc_aligned(void* ptr, size_t size, size_t alignment) noexcept
{
    const size_t total = size + xr_reserved_tail;
    const size_t alloc_size = total > 0 ? total : 1;
    if (alignment <= alignof(std::max_align_t))
        return std::realloc(ptr, alloc_size);
    if (!ptr)
        return xr_pure_malloc_aligned(size, alignment);
    void* next = xr_pure_malloc_aligned(size, alignment);
    if (!next)
        return nullptr;
#if defined(XR_PLATFORM_APPLE)
    const size_t old_bytes = malloc_size(ptr);
#else
    const size_t old_bytes = malloc_usable_size(ptr);
#endif
    const size_t copy_bytes = std::min(old_bytes, size);
    if (copy_bytes > 0)
        std::memcpy(next, ptr, copy_bytes);
    std::free(ptr);
    return next;
}

#define xr_internal_malloc(size) malloc(size + xr_reserved_tail)
#define xr_internal_malloc_aligned(size, alignment) xr_pure_malloc_aligned(size, alignment)
#define xr_internal_malloc_nothrow(size) malloc(size + xr_reserved_tail)
#define xr_internal_malloc_nothrow_aligned(size, alignment) xr_pure_malloc_aligned(size, alignment)
#define xr_internal_small_alloc(size) malloc(size + xr_reserved_tail)
#define xr_internal_small_free(ptr) free(ptr)

#define xr_internal_realloc(ptr, size) realloc(ptr, size + xr_reserved_tail)
#define xr_internal_realloc_aligned(ptr, size, alignment) xr_pure_realloc_aligned(ptr, size, alignment)

#define xr_internal_free(ptr) free(ptr)
#define xr_internal_free_size(ptr, size) free(ptr)
#define xr_internal_free_aligned(ptr, alignment) free(ptr)
#define xr_internal_free_size_aligned(ptr, size, alignment) free(ptr)
#else
#error Please, define explicitly which allocator you want to use
#endif

xrMemory Memory;
// Also used in src\xrCore\xrDebug.cpp to prevent use of g_pStringContainer before it initialized
bool shared_str_initialized = false;

void xrMemory::_initialize()
{
    ZoneScoped;
    g_pStringContainer = xr_new<str_container>();
    shared_str_initialized = true;
    g_pSharedMemoryContainer = xr_new<smem_container>();
}

void xrMemory::_destroy()
{
    ZoneScoped;
    xr_delete(g_pSharedMemoryContainer);
    xr_delete(g_pStringContainer);
}

void vminfo(size_t* _free, size_t* reserved, size_t* committed)
{
#if defined(XR_PLATFORM_LINUX)
    struct sysinfo si;
    sysinfo(&si);
    *_free = si.freeram * si.mem_unit;
    *reserved = si.bufferram * si.mem_unit;
    *committed = (si.totalram - si.freeram + si.totalswap - si.freeswap) * si.mem_unit;
#endif
}

void log_vminfo()
{
    size_t w_free, w_reserved, w_committed;
    vminfo(&w_free, &w_reserved, &w_committed);
    Msg("* [ %s ]: free[%zu K], reserved[%zu K], committed[%zu K]", XR_PLATFORM_NAME, w_free / 1024, w_reserved / 1024,
        w_committed / 1024);
}

size_t xrMemory::mem_usage()
{
#if defined(XR_PLATFORM_LINUX) || defined(XR_PLATFORM_APPLE)
    struct rusage ru;
    getrusage(RUSAGE_SELF, &ru);
    return (size_t)ru.ru_maxrss;
#else
    return 0;
#endif
}

void xrMemory::mem_compact()
{
    /*
    Следующая команда, в целом, не нужна.
    Современные аллокаторы достаточно грамотно и когда нужно возвращают память операционной системе.
    Эта строчка нужна, скорее всего, в определённых ситуациях, вроде использования файлов отображаемых в память,
    которые требуют большие свободные области памяти.
    */
    // HeapCompact(GetProcessHeap(), 0);
    if (g_pStringContainer)
        g_pStringContainer->clean();
    if (g_pSharedMemoryContainer)
        g_pSharedMemoryContainer->clean();
}

void* xrMemory::mem_alloc(size_t size)
{
    const auto result = xr_internal_malloc(size);
    // TracyAlloc(result, size);
    return result;
}

void* xrMemory::mem_alloc(size_t size, size_t alignment)
{
    const auto result = xr_internal_malloc_aligned(size, alignment);
    // TracyAlloc(result, size);
    return result;
}

void* xrMemory::mem_alloc(size_t size, const std::nothrow_t&) noexcept
{
    const auto result = xr_internal_malloc_nothrow(size);
    // TracyAlloc(result, size);
    return result;
}

void* xrMemory::mem_alloc(size_t size, size_t alignment, const std::nothrow_t&) noexcept
{
    const auto result = xr_internal_malloc_nothrow_aligned(size, alignment);
    // TracyAlloc(result, size);
    return result;
}

void* xrMemory::small_alloc(size_t size) noexcept
{
    const auto result = xr_internal_small_alloc(size);
    // TracyAllocN(result, size, "small alloc");
    return result;
}

void xrMemory::small_free(void* ptr) noexcept
{
    // TracyFree(ptr);
    xr_internal_small_free(ptr);
}

void* xrMemory::mem_realloc(void* ptr, size_t size)
{
    // TracyFree(ptr);
    const auto result = xr_internal_realloc(ptr, size);
    // TracyAllocN(result, size, "realloc");
    return result;
}

void* xrMemory::mem_realloc(void* ptr, size_t size, size_t alignment)
{
    // TracyFree(ptr);
    const auto result = xr_internal_realloc_aligned(ptr, size, alignment);
    // TracyAllocN(result, size, "realloc");
    return result;
}

void xrMemory::mem_free(void* ptr)
{
    // TracyFree(ptr);
    xr_internal_free(ptr);
}

void xrMemory::mem_free(void* ptr, size_t alignment)
{
    // TracyFree(ptr);
    xr_internal_free_aligned(ptr, alignment);
}

// xr_strdup
pstr xr_strdup(pcstr string)
{
#ifdef USE_MIMALLOC
    return mi_strdup(string);
#else
    VERIFY(string);
    size_t len = xr_strlen(string) + 1;
    auto memory = static_cast<char*>(xr_malloc(len));
    CopyMemory(memory, string, len);
    return memory;
#endif
}

// Omit global operator new/delete overrides under ThreadSanitizer so
// libclang_rt.tsan_cxx owns C++ allocation interception without duplicate symbols.
#if !(defined(__has_feature) && __has_feature(thread_sanitizer)) && !defined(__SANITIZE_THREAD__)
[[nodiscard]] void* operator new(size_t size)
{
    return Memory.mem_alloc(size);
}

[[nodiscard]] void* operator new[](size_t size)
{
    return Memory.mem_alloc(size);
}

[[nodiscard]] void* operator new(size_t size, const std::nothrow_t&) noexcept
{
    return Memory.mem_alloc(size);
}

[[nodiscard]] void* operator new[](size_t size, const std::nothrow_t&) noexcept
{
    return Memory.mem_alloc(size);
}

[[nodiscard]] void* operator new(size_t size, std::align_val_t alignment)
{
    return Memory.mem_alloc(size, static_cast<size_t>(alignment));
}

[[nodiscard]] void* operator new[](size_t size, std::align_val_t alignment)
{
    return Memory.mem_alloc(size, static_cast<size_t>(alignment));
}

[[nodiscard]] void* operator new(size_t size, std::align_val_t alignment, const std::nothrow_t&) noexcept
{
    return Memory.mem_alloc(size, static_cast<size_t>(alignment));
}

[[nodiscard]] void* operator new[](size_t size, std::align_val_t alignment, const std::nothrow_t&) noexcept
{
    return Memory.mem_alloc(size, static_cast<size_t>(alignment));
}

void operator delete(void* ptr) noexcept
{
    Memory.mem_free(ptr);
}

void operator delete[](void* ptr) noexcept
{
    Memory.mem_free(ptr);
}

void operator delete(void* ptr, std::align_val_t alignment) noexcept
{
    Memory.mem_free(ptr, static_cast<size_t>(alignment));
}

void operator delete[](void* ptr, std::align_val_t alignment) noexcept
{
    Memory.mem_free(ptr, static_cast<size_t>(alignment));
}

void operator delete(void* ptr, size_t) noexcept
{
    Memory.mem_free(ptr);
}

void operator delete[](void* ptr, size_t) noexcept
{
    Memory.mem_free(ptr);
}

void operator delete(void* ptr, size_t, std::align_val_t alignment) noexcept
{
    Memory.mem_free(ptr, static_cast<size_t>(alignment));
}

void operator delete[](void* ptr, size_t, std::align_val_t alignment) noexcept
{
    Memory.mem_free(ptr, static_cast<size_t>(alignment));
}
#endif

void* xr_malloc(size_t size)
{
    return Memory.mem_alloc(size);
}

void* xr_realloc(void* ptr, size_t size)
{
    return Memory.mem_realloc(ptr, size);
}

u64 QueryPhysicalMemoryBytes() noexcept
{
#if defined(XR_PLATFORM_APPLE)
    u64 memsize = 0;
    size_t len = sizeof(memsize);
    if (sysctlbyname("hw.memsize", &memsize, &len, nullptr, 0) == 0 && memsize > 0)
        return memsize;
    return 0;
#elif defined(XR_PLATFORM_LINUX)
    if (FILE* f = std::fopen("/proc/meminfo", "r"))
    {
        char line[256]{};
        unsigned long long kb = 0;
        bool found = false;
        while (std::fgets(line, sizeof(line), f))
        {
            if (std::sscanf(line, "MemTotal: %llu kB", &kb) == 1 && kb > 0)
            {
                found = true;
                break;
            }
        }
        std::fclose(f);
        if (found)
            return static_cast<u64>(kb) * 1024ull;
    }
    struct sysinfo si{};
    if (sysinfo(&si) == 0 && si.totalram > 0 && si.mem_unit > 0)
        return static_cast<u64>(si.totalram) * static_cast<u64>(si.mem_unit);
    return 0;
#else
    return 0;
#endif
}

MemoryBudgetTier ClassifyMemoryBudgetTier(u64 phys_bytes) noexcept
{
    if (phys_bytes == 0 || phys_bytes <= kMemoryBudgetLowTierMaxBytes)
        return MemoryBudgetTier::Low8GiB;
    return MemoryBudgetTier::Standard16GiBPlus;
}
