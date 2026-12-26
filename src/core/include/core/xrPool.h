#pragma once
#include "core/xrDebug_macros.h"

#include <cstring>

template <class T, size_t granularity> class poolSS
{
    T* list;
    xr_vector<T*> blocks;

    static T* read_next(const T* p)
    {
        static_assert(sizeof(T) >= sizeof(T*), "poolSS element must be at least pointer-sized");
        T* next = nullptr;
        std::memcpy(&next, static_cast<const void*>(p), sizeof(next));
        return next;
    }

    static void write_next(T* p, T* next)
    {
        static_assert(sizeof(T) >= sizeof(T*), "poolSS element must be at least pointer-sized");
        std::memcpy(static_cast<void*>(p), &next, sizeof(next));
    }

    void block_create()
    {
        constexpr size_t count = granularity - 1; // minus one. Correct. See partition logic below.

        // Allocate
        VERIFY(nullptr == list);
        list = xr_alloc<T>(granularity);
        blocks.push_back(list);

        // Partition
        for (size_t it = 0; it < count; it++)
        {
            T* E = list + it;
            write_next(E, E + 1);
        }
        write_next(list + count, nullptr);
    }

public:
    poolSS() : list(nullptr) {}
    ~poolSS()
    {
        for (auto& block : blocks)
            xr_free(block);
    }
    T* create()
    {
        if (0 == list)
            block_create();

        T* E = list;
        list = read_next(list);
        return new (E) T();
    }
    void destroy(T*& P)
    {
        P->~T();
        write_next(P, list);
        list = P;
        P = nullptr;
    }
    void clear()
    {
        list = nullptr;
        for (auto& block : blocks)
            xr_free(block);
        blocks.clear();
    }
};
