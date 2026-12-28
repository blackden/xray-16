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
    auto it = std::lower_bound(container.begin(), container.end(), &sv, smem_search);
    const auto saved_place = it;
    if (container.end() != it)
    {
        // supposedly found
        for (;; ++it)
        {
            if (it == container.end())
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
        container.insert(saved_place, result);
    }

    // exit
    return result;
}

void smem_container::clean()
{
    ScopeLock scope(&lock);
    for (auto& v : container)
    {
        if (v && v->dwReference.load(std::memory_order_acquire) == 0u)
        {
            xr_free(v);
            v = nullptr;
        }
    }
    container.erase(std::remove(container.begin(), container.end(), static_cast<smem_value*>(nullptr)),
                    container.end());
    if (container.empty())
        container.clear();
}

void smem_container::dump()
{
    ScopeLock scope(&lock);
    FILE* F = fopen("x:\\$smem_dump$.txt", "w");
    if (!F)
        return;
    for (auto& v : container)
    {
        fprintf(F, "%4u : crc[%6x], %u bytes\n", v->dwReference.load(std::memory_order_acquire), v->dwCRC, v->dwLength);
    }
    fclose(F);
}

size_t smem_container::stat_economy() const
{
    ptrdiff_t counter = 0;
    {
        ScopeLock scope(&lock);
        counter -= sizeof(*this);
        counter -= sizeof(cdb::allocator_type);
        constexpr ptrdiff_t node_size = 20; // XXX: refactor
        for (auto& v : container)
        {
            const u32 refs = v->dwReference.load(std::memory_order_acquire);
            counter -= 16;
            counter -= node_size;
            counter += (ptrdiff_t(refs) - 1) * ptrdiff_t(v->dwLength);
        }
    }

    return size_t(counter / ptrdiff_t(1024));
}
