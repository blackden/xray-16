#pragma once
#include "core/xr_types.h"
#include "core/xrDebug_macros.h"

#include <type_traits>
#include <utility>

// deprecated, use xr_array instead
template <class T, size_t dim> class svector
{
public:
    typedef size_t size_type;
    typedef T value_type;
    typedef value_type* iterator;
    typedef const value_type* const_iterator;
    typedef value_type& reference;
    typedef const value_type& const_reference;

private:
    value_type array[dim];
    u32 count;

public:
    svector() : count(0) {}
    svector(iterator p, size_t c) { assign(p, c); }
    IC iterator begin() { return array; }
    IC iterator end() { return array + count; }
    IC const_iterator begin() const { return array; }
    IC const_iterator end() const { return array + count; }
    IC const_iterator cbegin() const { return array; }
    IC const_iterator cend() const { return array + count; }
    IC u32 size() const { return count; }
    IC void clear() { count = 0; }

    IC void resize(size_t c)
    {
        VERIFY(c <= dim);
        count = static_cast<u32>(c);
    }

    IC void reserve(size_t c) {}

    IC void push_back(const_reference e)
    {
        VERIFY(count < dim);
        array[count++] = e;
    }

    IC void pop_back()
    {
        VERIFY(count);
        count--;
    }

    IC reference operator[](u32 id)
    {
        VERIFY(id < count);
        return array[id];
    }

    IC const_reference operator[](u32 id) const
    {
        VERIFY(id < count);
        return array[id];
    }

    IC reference front()
    {
        VERIFY(!empty());
        return array[0];
    }
    IC reference back()
    {
        VERIFY(!empty());
        return array[count - 1];
    }

    IC reference last()
    {
        VERIFY(count < dim);
        return array[count];
    }

    IC const_reference front() const
    {
        VERIFY(!empty());
        return array[0];
    }
    IC const_reference back() const
    {
        VERIFY(!empty());
        return array[count - 1];
    }
    IC const_reference last() const
    {
        VERIFY(count < dim);
        return array[count];
    }

    IC void inc()
    {
        VERIFY(count < dim);
        count++;
    }
    IC bool empty() const { return 0 == count; }
    IC void erase(u32 id)
    {
        VERIFY(id < count);
        count--;
        for (u32 i = id; i < count; i++)
            array[i] = std::move(array[i + 1]);
    }

    IC void erase(iterator it) { erase(u32(it - begin())); }
    IC void insert(u32 id, const_reference V)
    {
        VERIFY(id <= count);
        VERIFY(count < dim);
        value_type val(V);
        for (u32 i = count; i > id; --i)
            array[i] = std::move(array[i - 1]);
        count++;
        array[id] = std::move(val);
    }
    IC void assign(const_iterator p, size_t c)
    {
        VERIFY(c <= dim);
        if constexpr (std::is_trivially_copyable_v<value_type>)
        {
            if (c > 0)
                CopyMemory(array, p, c * sizeof(value_type));
        }
        else
        {
            for (size_t i = 0; i < c; ++i)
                array[i] = p[i];
        }
        count = static_cast<u32>(c);
    }
    IC bool equal(const svector<value_type, dim>& base) const
    {
        if (size() != base.size())
            return false;
        for (u32 cmp = 0; cmp < size(); cmp++)
            if ((*this)[cmp] != base[cmp])
                return false;
        return true;
    }
};
