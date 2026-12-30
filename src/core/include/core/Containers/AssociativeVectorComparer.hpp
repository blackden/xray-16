////////////////////////////////////////////////////////////////////////////
//	Module 		: AssociativeVectorComparer.hpp
//	Created 	: 14.10.2005
//  Modified 	: 14.10.2005
//	Author		: Dmitriy Iassenev
//	Description : associative vector compare predicate template class
////////////////////////////////////////////////////////////////////////////

#pragma once
#include <cmath>
#include <functional>
#include <type_traits>
#include <utility>

template <typename TKey, typename TValue, typename TComparer> class AssociativeVectorComparer : public TComparer
{
    using inherited = TComparer;

public:
    using TItem = std::pair<TKey, TValue>;

    AssociativeVectorComparer() {}
    AssociativeVectorComparer(const TComparer& comparer) : inherited(comparer) {}
    bool operator()(const TKey& lhs, const TKey& rhs) const
    {
        if constexpr (std::is_floating_point_v<TKey> &&
                      (std::is_same_v<TComparer, std::less<TKey>> || std::is_same_v<TComparer, std::greater<TKey>>))
        {
            const bool lhs_nan = std::isnan(lhs);
            const bool rhs_nan = std::isnan(rhs);
            if (lhs_nan)
                return !rhs_nan;
            if (rhs_nan)
                return false;
        }
        return inherited::operator()(lhs, rhs);
    }
    bool operator()(const TItem& lhs, const TItem& rhs) const { return operator()(lhs.first, rhs.first); }
    bool operator()(const TItem& lhs, const TKey& rhs) const { return operator()(lhs.first, rhs); }
    bool operator()(const TKey& lhs, const TItem& rhs) const { return operator()(lhs, rhs.first); }
};
