#include "stdafx.h"
#pragma hdrstop // huh?
#include "core/Threading/Lock.hpp"

#include <algorithm>
#include <new>

using namespace std;

smem_container* g_pSharedMemoryContainer = nullptr;

smem_container::smem_container()
#ifdef CONFIG_PROFILE_LOCKS
    : lock(MUTEX_PROFILE_ID(smem_container))
#endif // CONFIG_PROFILE_LOCKS
{
}

smem_container::~smem_container()
{
    clean();
}

smem_value* smem_container::dock(u32 dwCRC, u32 dwLength, void* ptr)
{
    if (!dwCRC || !dwLength || !ptr)
    {
        VERIFY(dwCRC && dwLength && ptr);
        return nullptr;
    }

    ScopeLock scope(&lock);
    smem_value* result = nullptr;

    // search a place to insert
    smem_value sv{};
    sv.dwReference.store(0u, std::memory_order_relaxed);
    sv.dwCRC = dwCRC;
    sv.dwLength = dwLength;
    cdb& bucket = buckets[dwCRC & (kBucketCount - 1)];
    auto it = std::lower_bound(bucket.begin(), bucket.end(), &sv, smem_search);
    const auto saved_place = it;
    if (bucket.end() != it)
    {
        // supposedly found
        for (;; ++it)
        {
            if (it == bucket.end())
                break;
            if ((*it)->dwCRC != dwCRC)
                break;
            if ((*it)->dwLength != dwLength)
                break;
            if (0 == memcmp((*it)->value, ptr, dwLength))
            {
                // really found
                result = *it;
                result->dwReference.fetch_add(1u, std::memory_order_acq_rel);
                break;
            }
        }
    }

    // if not found - create new entry
    if (nullptr == result)
    {
        result = (smem_value*)xr_malloc(sizeof(smem_value) + dwLength);
        ::new (&result->dwReference) std::atomic<u32>(1u);
        result->dwCRC = dwCRC;
        result->dwLength = dwLength;
        result->_align_16 = 0u;
        CopyMemory(result->value, ptr, dwLength);
        bucket.insert(saved_place, result);
    }

    // exit
    return result;
}

void smem_container::clean()
{
    ScopeLock scope(&lock);
    for (auto& bucket : buckets)
    {
        if (bucket.empty())
            continue;

        bool removed = false;
        for (auto& v : bucket)
        {
            if (v && v->dwReference.load(std::memory_order_acquire) == 0u)
            {
                xr_free(v);
                v = nullptr;
                removed = true;
            }
        }
        if (removed)
        {
            bucket.erase(std::remove(bucket.begin(), bucket.end(), static_cast<smem_value*>(nullptr)), bucket.end());
        }
    }
}

void smem_container::dump()
{
    ScopeLock scope(&lock);
    FILE* F = fopen("x:\\$smem_dump$.txt", "w");
    if (!F)
        return;
    for (const auto& bucket : buckets)
    {
        for (const auto& v : bucket)
        {
            fprintf(F, "%4u : crc[%6x], %u bytes\n", v->dwReference.load(std::memory_order_acquire), v->dwCRC,
                    v->dwLength);
        }
    }
    fclose(F);
}

size_t smem_container::stat_economy() const
{
    ptrdiff_t counter = 0;
    {
        ScopeLock scope(&lock);
        counter -= static_cast<ptrdiff_t>(sizeof(*this));
        counter -= static_cast<ptrdiff_t>(sizeof(cdb::allocator_type));
        constexpr ptrdiff_t node_size = 20; // XXX: refactor
        for (const auto& bucket : buckets)
        {
            for (const auto& v : bucket)
            {
                const u32 refs = v->dwReference.load(std::memory_order_acquire);
                counter -= 16;
                counter -= node_size;
                counter += (ptrdiff_t(refs) - 1) * ptrdiff_t(v->dwLength);
            }
        }
    }

    const ptrdiff_t kb = counter / ptrdiff_t(1024);
    return kb > 0 ? static_cast<size_t>(kb) : 0u;
}
