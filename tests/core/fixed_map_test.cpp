// CTest `core_fixed_map` (Wave A, Milestone A2): 1-to-1 regression tests for xr_fixed_map
//  - Test A: non-trivial mapped type across multiple resize() steps (64 -> 128 -> 256), destructor
//    invocation on old [0..old_limit) nodes before deallocate, clear() + add() resetting second = T{},
//    and zero live instances / zero leaks on destroy().
//  - Test B: pointer keys across unrelated heap allocations using std::less<K> total ordering.
//  - Test C: floating-point keys with NaN without corrupting the root node or breaking BST order.

#include "common/xr_test.hpp"

#include "core/xrCore.h"

#include "core/Containers/FixedMap.h"

#include <atomic>
#include <cmath>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <type_traits>
#include <vector>

namespace
{
struct NonTrivialStruct
{
    static inline std::atomic<int> live_count{0};

    std::string label;
    xr_vector<int> payload;
    int tag{0};

    NonTrivialStruct() { live_count.fetch_add(1, std::memory_order_relaxed); }

    NonTrivialStruct(const NonTrivialStruct& other) : label(other.label), payload(other.payload), tag(other.tag)
    {
        live_count.fetch_add(1, std::memory_order_relaxed);
    }

    NonTrivialStruct(NonTrivialStruct&& other) noexcept
        : label(std::move(other.label)), payload(std::move(other.payload)), tag(other.tag)
    {
        other.tag = 0;
        live_count.fetch_add(1, std::memory_order_relaxed);
    }

    NonTrivialStruct& operator=(const NonTrivialStruct& other) = default;
    NonTrivialStruct& operator=(NonTrivialStruct&& other) noexcept
    {
        if (this != &other)
        {
            label = std::move(other.label);
            payload = std::move(other.payload);
            tag = other.tag;
            other.tag = 0;
        }
        return *this;
    }

    ~NonTrivialStruct() { live_count.fetch_sub(1, std::memory_order_relaxed); }
};

void test_nontrivial_resize_clear_and_destroy()
{
    NonTrivialStruct::live_count.store(0, std::memory_order_relaxed);

    {
        xr_fixed_map<int, NonTrivialStruct> map;
        CHECK_EQ(NonTrivialStruct::live_count.load(std::memory_order_relaxed), 0);
        CHECK_EQ(map.allocated(), size_t{0});

        constexpr int kInsertCount = 150;
        for (int i = 0; i < kInsertCount; ++i)
        {
            {
                NonTrivialStruct val;
                val.label = "heap_allocated_label_exceeding_sso_capacity_" + std::to_string(i);
                val.payload.assign(32, i * 3 + 1);
                val.tag = i + 1000;
                map.insert(i, val);
            }

            // Every resize() (0->64->128->256) must destroy old [0..old_limit) nodes.
            CHECK_EQ(static_cast<size_t>(NonTrivialStruct::live_count.load(std::memory_order_relaxed)),
                     map.allocated());
        }

        CHECK_EQ(map.size(), static_cast<size_t>(kInsertCount));
        CHECK_EQ(map.allocated(), size_t{256});
        CHECK_EQ(NonTrivialStruct::live_count.load(std::memory_order_relaxed), 256);

        for (int i = 0; i < kInsertCount; ++i)
        {
            auto* node = map.insert(i);
            CHECK(node != nullptr);
            CHECK_EQ(node->second.tag, i + 1000);
            CHECK_EQ(node->second.payload.size(), size_t{32});
            CHECK_EQ(node->second.payload[0], i * 3 + 1);
        }

        // clear() preserves capacity for reuse, and add() must reset node->second = T{}.
        map.clear();
        CHECK(map.empty());
        CHECK_EQ(map.allocated(), size_t{256});
        CHECK_EQ(NonTrivialStruct::live_count.load(std::memory_order_relaxed), 256);

        auto* reused = map.insert(4242);
        CHECK(reused != nullptr);
        CHECK_EQ(reused->first, 4242);
        CHECK(reused->second.label.empty());
        CHECK(reused->second.payload.empty());
        CHECK_EQ(reused->second.tag, 0);
        CHECK_EQ(NonTrivialStruct::live_count.load(std::memory_order_relaxed), 256);

        // Also test operator[] default reset on another reused slot.
        NonTrivialStruct& slot1 = map[9999];
        CHECK(slot1.label.empty());
        CHECK(slot1.payload.empty());
        CHECK_EQ(slot1.tag, 0);
        slot1.tag = 77;
        CHECK_EQ(map.insert(9999)->second.tag, 77);

        map.destroy();
        CHECK_EQ(map.allocated(), size_t{0});
        CHECK_EQ(map.size(), size_t{0});
        CHECK_EQ(NonTrivialStruct::live_count.load(std::memory_order_relaxed), 0);
    }

    CHECK_EQ(NonTrivialStruct::live_count.load(std::memory_order_relaxed), 0);
}

void test_pointer_keys_total_order()
{
    constexpr size_t kAllocCount = 100;
    std::vector<std::unique_ptr<int>> allocs;
    allocs.reserve(kAllocCount);
    for (size_t i = 0; i < kAllocCount; ++i)
        allocs.push_back(std::make_unique<int>(static_cast<int>(i)));

    xr_fixed_map<void*, int> map;
    // Insert in scrambled stride order to trigger multi-level BST routing and resize (64 -> 128).
    for (size_t step = 0; step < kAllocCount; ++step)
    {
        const size_t idx = (step * 37) % kAllocCount;
        map.insert(allocs[idx].get(), static_cast<int>(idx * 11));
    }

    CHECK_EQ(map.size(), kAllocCount);
    CHECK_EQ(map.allocated(), size_t{128});

    for (size_t i = 0; i < kAllocCount; ++i)
    {
        auto* node = map.insert(allocs[i].get());
        CHECK(node != nullptr);
        CHECK_EQ(node->first, static_cast<void*>(allocs[i].get()));
        CHECK_EQ(node->second, static_cast<int>(i * 11));
    }
    CHECK_EQ(map.size(), kAllocCount);

    xr_vector<xr_fixed_map<void*, int>::value_type*, xr_allocator<xr_fixed_map<void*, int>::value_type*>> ordered;
    map.get_left_right_p(ordered);
    CHECK_EQ(ordered.size(), kAllocCount);
    std::less<void*> ptr_less;
    for (size_t i = 1; i < ordered.size(); ++i)
        CHECK(ptr_less(ordered[i - 1]->first, ordered[i]->first));
}

void test_float_nan_root_and_ordering()
{
    const float nan_pos = std::numeric_limits<float>::quiet_NaN();
    const float nan_neg = -std::numeric_limits<float>::quiet_NaN();

    {
        xr_fixed_map<float, int> map;
        map.insert(10.0f, 100);
        map.insert(nan_pos, 999);
        map.insert(5.0f, 50);

        CHECK_EQ(map.size(), size_t{3});
        CHECK_EQ(map.at_index(0).first, 10.0f);
        CHECK_EQ(map.at_index(0).second, 100);

        auto* found_root = map.insert(10.0f);
        CHECK(found_root != nullptr);
        CHECK_EQ(found_root->second, 100);

        auto* found_five = map.insert(5.0f);
        CHECK(found_five != nullptr);
        CHECK_EQ(found_five->second, 50);

        auto* found_nan = map.insert(nan_pos);
        CHECK(found_nan != nullptr);
        CHECK(std::isnan(found_nan->first));
        CHECK_EQ(found_nan->second, 999);

        // Any NaN falls into the same equivalence class without inserting a duplicate or touching root.
        auto* found_nan_neg = map.insert(nan_neg);
        CHECK_EQ(found_nan_neg, found_nan);
        CHECK_EQ(map.size(), size_t{3});
        CHECK_EQ(map.at_index(0).first, 10.0f);
        CHECK_EQ(map.at_index(0).second, 100);

        xr_vector<xr_fixed_map<float, int>::value_type*, xr_allocator<xr_fixed_map<float, int>::value_type*>> ordered;
        map.get_left_right_p(ordered);
        CHECK_EQ(ordered.size(), size_t{3});
        if (ordered.size() == 3)
        {
            CHECK(std::isnan(ordered[0]->first));
            CHECK_EQ(ordered[0]->second, 999);
            CHECK_EQ(ordered[1]->first, 5.0f);
            CHECK_EQ(ordered[1]->second, 50);
            CHECK_EQ(ordered[2]->first, 10.0f);
            CHECK_EQ(ordered[2]->second, 100);
        }
    }

    // insert_anyway() with NaN and finite keys must also keep root 10.0f intact and preserve BST order.
    {
        xr_fixed_map<float, int> map;
        map.insert_anyway(10.0f, 1);
        map.insert_anyway(nan_pos, 2);
        map.insert_anyway(nan_neg, 3);
        map.insert_anyway(5.0f, 4);
        map.insert_anyway(10.0f, 5);

        CHECK_EQ(map.size(), size_t{5});
        CHECK_EQ(map.at_index(0).first, 10.0f);
        CHECK_EQ(map.at_index(0).second, 1);

        xr_vector<xr_fixed_map<float, int>::value_type*, xr_allocator<xr_fixed_map<float, int>::value_type*>> nodes;
        map.get_left_right_p(nodes);
        CHECK_EQ(nodes.size(), size_t{5});
        if (nodes.size() == 5)
        {
            CHECK(std::isnan(nodes[0]->first));
            CHECK(std::isnan(nodes[1]->first));
            CHECK_EQ(nodes[2]->first, 5.0f);
            CHECK_EQ(nodes[3]->first, 10.0f);
            CHECK_EQ(nodes[4]->first, 10.0f);
        }
    }
}

void test_insert_anyway_aliasing_key_on_resize()
{
    xr_fixed_map<std::string, int> map;
    for (int i = 0; i < 64; ++i)
        map.insert("key_long_enough_to_heap_allocate_" + std::to_string(i), i);

    CHECK_EQ(map.size(), size_t{64});
    CHECK_EQ(map.allocated(), size_t{64});

    const std::string expected = map.at_index(0).first;
    // Passing a const-ref to an existing node's key when pool == limit triggers resize() and
    // must not dereference freed nodes[] in add(const K& key).
    auto* inserted = map.insert_anyway(map.at_index(0).first, 999);
    CHECK(inserted != nullptr);
    if (inserted)
    {
        CHECK_EQ(inserted->first, expected);
        CHECK_EQ(inserted->second, 999);
    }
}
} // namespace

int main()
{
    static_assert(!std::is_copy_constructible_v<xr_fixed_map<int, int>> &&
                  !std::is_copy_assignable_v<xr_fixed_map<int, int>>);

    test_nontrivial_resize_clear_and_destroy();
    test_pointer_keys_total_order();
    test_float_nan_root_and_ordering();
    test_insert_anyway_aliasing_key_on_resize();
    return xr_test::finish("core_fixed_map");
}
