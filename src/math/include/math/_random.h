#ifndef _LOCAL_RAND
#define _LOCAL_RAND
#include "math/math_types.h"

#include <atomic>

/*
u32 dwRandSeed;
IC u32 dwfRandom(u32 dwRange)
{
u32 dwResult;
__asm {
mov eax,dwRange _eax = dwRange
imul edx,dwRandSeed,08088405H
inc edx
mov dwRandSeed,edx dwRandSeed = (dwRandSeed * 08088405H)+1
mul edx return (u64(dwRange) * u64(dwRandSeed)) >> 32
mov dwResult,edx
}
return(dwResult);
}
*/

class CRandom
{
    std::atomic<u32> holdrand{1u};

public:
    CRandom() : holdrand(1u) {};
    CRandom(s32 _seed) : holdrand(static_cast<u32>(_seed)) {};
    CRandom(const CRandom& other) noexcept : holdrand(other.holdrand.load(std::memory_order_relaxed)) {}
    CRandom& operator=(const CRandom& other) noexcept
    {
        if (this != &other)
            holdrand.store(other.holdrand.load(std::memory_order_relaxed), std::memory_order_relaxed);
        return *this;
    }

    void seed(s32 val) { holdrand.store(static_cast<u32>(val), std::memory_order_relaxed); }
    s32 maxI() { return 32767; }
    ICN s32 randI() noexcept
    {
        u32 cur = holdrand.load(std::memory_order_relaxed);
        u32 next;
        do
        {
            next = cur * 214013u + 2531011u;
        } while (!holdrand.compare_exchange_weak(cur, next, std::memory_order_relaxed, std::memory_order_relaxed));
        return static_cast<s32>((next >> 16) & 0x7fffU);
    }
    s32 randI(s32 max)
    {
        XR_MATH_ASSERT(max);
        return randI() % max;
    };
    s32 randI(s32 min, s32 max) { return min + randI(max - min); }
    s32 randIs(s32 range) { return randI(-range, range); }
    s32 randIs(s32 range, s32 offs) { return offs + randIs(range); }
    float maxF() { return 32767.f; }
    float randF() { return float(randI()) / maxF(); }
    float randF(float max) { return randF() * max; }
    float randF(float min, float max) { return min + randF(max - min); }
    float randFs(float range) { return randF(-range, range); }
    float randFs(float range, float offs) { return offs + randFs(range); }
};

extern CRandom Random;

#endif
