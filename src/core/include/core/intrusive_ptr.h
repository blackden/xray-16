////////////////////////////////////////////////////////////////////////////
//	Module 		: intrusive_ptr.h
//	Created 	: 30.07.2004
//  Modified 	: 8.11.2016 by Im-Dex
//	Author		: Dmitriy Iassenev
//	Description : Intrusive pointer template
////////////////////////////////////////////////////////////////////////////

#pragma once

#include <atomic>
#include <functional>

struct intrusive_base
{
    intrusive_base() XR_NOEXCEPT : m_ref_count(0) {}
    intrusive_base(const intrusive_base&) XR_NOEXCEPT : m_ref_count(0) {}
    intrusive_base& operator=(const intrusive_base&) XR_NOEXCEPT { return *this; }

    template <typename T> void release(T* object) XR_NOEXCEPT
    {
        try
        {
            xr_delete(object);
        }
        catch (...)
        {
        }
    }

    void acquire() XR_NOEXCEPT { m_ref_count.fetch_add(1, std::memory_order_relaxed); }

    bool release() XR_NOEXCEPT { return m_ref_count.fetch_sub(1, std::memory_order_acq_rel) == 1; }

    bool released() const XR_NOEXCEPT { return m_ref_count.load(std::memory_order_acquire) == 0; }

private:
    std::atomic<size_t> m_ref_count{0};
};

template <typename ObjectType, typename BaseType = intrusive_base> class intrusive_ptr
{
    using object_type = ObjectType;
    using base_type = BaseType;
    using self_type = intrusive_ptr<object_type, base_type>;

    static_assert(std::is_base_of_v<BaseType, ObjectType>, "ObjectType must be derived from the BaseType");

    object_type* m_object;

protected:
    void dec() XR_NOEXCEPT
    {
        if (!m_object)
            return;

        object_type* obj = m_object;
        m_object = nullptr;
        if (obj->release())
            obj->release(obj);
    }

public:
    intrusive_ptr() XR_NOEXCEPT : m_object(nullptr) {}

    intrusive_ptr(object_type* rhs) XR_NOEXCEPT : m_object(rhs)
    {
        if (m_object != nullptr)
            m_object->acquire();
    }

    intrusive_ptr(const self_type& rhs) XR_NOEXCEPT : m_object(rhs.m_object)
    {
        if (m_object != nullptr)
            m_object->acquire();
    }

    intrusive_ptr(self_type&& rhs) XR_NOEXCEPT : m_object(rhs.m_object) { rhs.m_object = nullptr; }

    ~intrusive_ptr() XR_NOEXCEPT { dec(); }

    self_type& operator=(object_type* rhs) XR_NOEXCEPT
    {
        if (m_object == rhs)
            return *this;
        if (rhs != nullptr)
            rhs->acquire();
        dec();
        m_object = rhs;

        return *this;
    }

    self_type& operator=(const self_type& rhs) XR_NOEXCEPT
    {
        object_type* next = rhs.m_object;
        if (m_object == next)
            return *this;
        if (next != nullptr)
            next->acquire();
        dec();
        m_object = next;

        return *this;
    }

    self_type& operator=(self_type&& rhs) XR_NOEXCEPT
    {
        if (this == &rhs)
            return *this;
        object_type* next = rhs.m_object;
        rhs.m_object = nullptr;
        dec();
        m_object = next;

        return *this;
    }

    object_type& operator*() const XR_NOEXCEPT
    {
        VERIFY(m_object);
        return *m_object;
    }

    object_type* operator->() const XR_NOEXCEPT
    {
        VERIFY(m_object);
        return m_object;
    }

    explicit operator bool() const XR_NOEXCEPT { return m_object != nullptr; }

    bool operator==(const self_type& rhs) const XR_NOEXCEPT { return m_object == rhs.m_object; }

    bool operator!=(const self_type& rhs) const XR_NOEXCEPT { return m_object != rhs.m_object; }

    bool operator<(const self_type& rhs) const XR_NOEXCEPT
    {
        return std::less<const object_type*>{}(m_object, rhs.m_object);
    }

    bool operator>(const self_type& rhs) const XR_NOEXCEPT
    {
        return std::less<const object_type*>{}(rhs.m_object, m_object);
    }

    void swap(self_type& rhs) XR_NOEXCEPT
    {
        object_type* tmp = m_object;
        m_object = rhs.m_object;
        rhs.m_object = tmp;
    }

    const object_type* get() const XR_NOEXCEPT { return m_object; }
};

template <typename object_type, typename base_type>
void swap(intrusive_ptr<object_type, base_type>& lhs, intrusive_ptr<object_type, base_type>& rhs) XR_NOEXCEPT
{
    lhs.swap(rhs);
}
