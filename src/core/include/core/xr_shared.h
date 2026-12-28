#ifndef xr_sharedH
#define xr_sharedH
#pragma once
// #include "_stl_extensions.h"
#include "core/xrstring.h"
#include "core/Threading/Lock.hpp"
#include "core/Threading/ScopeLock.hpp"
#include "xrCommon/xr_map.h"

#include <atomic>

class shared_value
{
public:
    std::atomic<u32> m_ref_cnt{0u};

    shared_value() = default;
    shared_value(const shared_value&) noexcept : m_ref_cnt{0u} {}
    shared_value& operator=(const shared_value&) noexcept { return *this; }
    virtual ~shared_value() = default;
};

template <class T> class shared_container
{
protected:
    typedef xr_map<shared_str, T*> SharedMap;
    typedef typename SharedMap::iterator SharedMapIt;
    mutable Lock m_lock;
    SharedMap container;

public:
    shared_container()
#ifdef CONFIG_PROFILE_LOCKS
        : m_lock(MUTEX_PROFILE_ID(shared_container))
#endif
    {
    }
    virtual ~shared_container()
    {
        ScopeLock scope(&m_lock);
        VERIFY(container.empty());
    }
    template <typename _on_new> T* dock(shared_str key, const _on_new& p)
    {
        ScopeLock scope(&m_lock);
        SharedMapIt I = container.find(key);
        if (I != container.end())
        {
            T* result = I->second;
            result->m_ref_cnt.fetch_add(1u, std::memory_order_acq_rel);
            return result;
        }

        T* result = xr_new<T>();
        result->m_ref_cnt.store(1u, std::memory_order_relaxed);
        if (p(key, result))
            container.emplace(key, result);
        else
            xr_delete(result);
        return result;
    }
    virtual void clean(bool force_destroy)
    {
        ScopeLock scope(&m_lock);
        SharedMapIt it = container.begin();
        SharedMapIt _E = container.end();
        if (force_destroy)
        {
            for (auto& [k, v] : container)
                xr_delete(v);
            container.clear();
        }
        else
        {
            for (; it != _E;)
            {
                T* sv = it->second;
                if (0u == sv->m_ref_cnt.load(std::memory_order_acquire))
                {
                    SharedMapIt i_current = it;
                    SharedMapIt i_next = ++it;
                    xr_delete(sv);
                    container.erase(i_current);
                    it = i_next;
                }
                else
                {
                    ++it;
                }
            }
        }
    }
};

template <class T> class shared_item
{
protected:
    T* p_;

protected:
    // ref-counting
    void destroy()
    {
        if (nullptr == p_)
            return;
        p_->m_ref_cnt.fetch_sub(1u, std::memory_order_acq_rel);
        p_ = nullptr;
    }
    void create(shared_item const& rhs)
    {
        T* v = rhs.p_;
        if (nullptr != v)
            v->m_ref_cnt.fetch_add(1u, std::memory_order_relaxed);
        destroy();
        p_ = v;
    }

public:
    // construction
    shared_item() { p_ = nullptr; }
    shared_item(shared_item const& rhs)
    {
        p_ = nullptr;
        create(rhs);
    }
    ~shared_item() { destroy(); }
    // assignment & accessors
    shared_item<T>& operator=(shared_item const& rhs)
    {
        create(rhs);
        return *this;
    }
    const T* get_value() { return p_; }
    // creating
    template <typename _on_new> void create(shared_str key, shared_container<T>* container, const _on_new& p)
    {
        T* v = container->dock(key, p);
        destroy();
        p_ = v;
    }
};

#endif
