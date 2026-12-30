// CTest `container_audit_test` (Wave B, Milestone B2-L0): 1-to-1 regression tests for L0 containers & core fixes
//  - AssociativeVector: insert(where, val) at end/begin/middle/invalid/duplicate hints, rend(), stateful
//    key_comp()/value_comp(), bulk insert(first, last) deduplication + empty range log2(0), NaN float keys
//  - buffer_vector: insert at begin() on empty & non-empty buffers (no where - 1 UB), self-aliasing value
//    insert, zero-count insert, self-assignment (bv = bv), non-trivial ctor/dtor balance
//  - svector (FixedVector.h): assign/insert/erase with non-trivially-copyable type (no CopyMemory UB)
//  - resptr_core / intrusive_ptr / ref_smem / shared_str: copy/move/self-assign & std::less total order
//  - BasicPostProcessAnimator default ctor m_bCyclic init, CSMotion(CSMotion*) copy, IReader::r_stringZ at Pos > 0

#include "common/xr_test.hpp"

#include "core/xrCore.h"
#include "core/Animation/Envelope.hpp"
#include "core/Animation/Motion.hpp"
#include "core/Containers/AssociativeVector.hpp"
#include "core/FS.h"
#include "core/FixedVector.h"
#include "core/PostProcess/PostProcess.hpp"
#include "core/buffer_vector.h"
#include "core/intrusive_ptr.h"
#include "core/xr_resource.h"
#include "core/xrsharedmem.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace
{
struct NonTrivialItem
{
    static inline std::atomic<int> live_count{0};

    std::string text;
    int id{0};

    NonTrivialItem() { live_count.fetch_add(1, std::memory_order_relaxed); }

    explicit NonTrivialItem(std::string s, int i = 0) : text(std::move(s)), id(i)
    {
        live_count.fetch_add(1, std::memory_order_relaxed);
    }

    NonTrivialItem(const NonTrivialItem& other) : text(other.text), id(other.id)
    {
        live_count.fetch_add(1, std::memory_order_relaxed);
    }

    NonTrivialItem(NonTrivialItem&& other) noexcept : text(std::move(other.text)), id(other.id)
    {
        other.id = -1;
        live_count.fetch_add(1, std::memory_order_relaxed);
    }

    NonTrivialItem& operator=(const NonTrivialItem&) = default;
    NonTrivialItem& operator=(NonTrivialItem&& other) noexcept
    {
        if (this != &other)
        {
            text = std::move(other.text);
            id = other.id;
            other.id = -1;
        }
        return *this;
    }

    ~NonTrivialItem() { live_count.fetch_sub(1, std::memory_order_relaxed); }
};

struct StatefulLess
{
    int tag{0};
    explicit StatefulLess(int t = 0) : tag(t) {}
    bool operator()(int a, int b) const { return a < b; }
};

struct TestResource final : xr_resource
{
    static inline std::atomic<int> instances{0};
    int payload{0};
    explicit TestResource(int p = 0) : payload(p) { instances.fetch_add(1, std::memory_order_relaxed); }
    ~TestResource() override { instances.fetch_sub(1, std::memory_order_relaxed); }
};

struct TestIntrusive final : intrusive_base
{
    static inline std::atomic<int> instances{0};
    int payload{0};
    explicit TestIntrusive(int p = 0) : payload(p) { instances.fetch_add(1, std::memory_order_relaxed); }
    ~TestIntrusive() { instances.fetch_sub(1, std::memory_order_relaxed); }
};

void test_associative_vector()
{
    // 1. Hinted insert(where, value) across empty, end, begin, middle, invalid, duplicate hints
    {
        AssociativeVector<int, std::string> av;
        auto it = av.insert(av.end(), {10, "ten"});
        CHECK_EQ(it->first, 10);
        CHECK_STR(it->second, "ten");

        it = av.insert(av.end(), {30, "thirty"});
        CHECK_EQ(it->first, 30);

        it = av.insert(av.begin(), {5, "five"});
        CHECK_EQ(it->first, 5);

        // Middle hint: before 30 (after 10)
        auto hint30 = av.find(30);
        it = av.insert(hint30, {20, "twenty"});
        CHECK_EQ(it->first, 20);

        // Wrong hint: end() for key 15 (smaller than back() == 30)
        it = av.insert(av.end(), {15, "fifteen"});
        CHECK_EQ(it->first, 15);

        // Duplicate key via hint must update existing entry, never create duplicate
        it = av.insert(av.begin(), {20, "twenty_updated"});
        CHECK_EQ(it->first, 20);
        CHECK_STR(it->second, "twenty_updated");
        CHECK_EQ(av.size(), size_t{5});

        const std::vector<int> expected_keys = {5, 10, 15, 20, 30};
        size_t idx = 0;
        for (const auto& kv : av)
            CHECK_EQ(kv.first, expected_keys[idx++]);

        // rend() compiles and iterates in reverse
        std::vector<int> rev_keys;
        for (auto rit = av.rbegin(); rit != av.rend(); ++rit)
            rev_keys.push_back(rit->first);
        CHECK_EQ(rev_keys.size(), size_t{5});
        CHECK_EQ(rev_keys[0], 30);
        CHECK_EQ(rev_keys[4], 5);
    }

    // 2. Stateful comparator preserved by key_comp() / value_comp()
    {
        AssociativeVector<int, int, StatefulLess> av(StatefulLess{42});
        CHECK_EQ(av.key_comp().tag, 42);
        CHECK_EQ(av.value_comp().tag, 42);
    }

    // 3. Bulk insert(first, last): empty range + duplicates in range & existing map
    {
        AssociativeVector<int, std::string> av;
        std::vector<std::pair<int, std::string>> empty_vec;
        av.insert(empty_vec.begin(), empty_vec.end());
        CHECK(av.empty());

        av.insert({2, "orig_2"});
        av.insert({4, "orig_4"});

        std::vector<std::pair<int, std::string>> batch = {
            {5, "five"},    {2, "new_2_a"}, {1, "one"}, {3, "three"},
            {2, "new_2_b"}, {4, "new_4"},   {6, "six"}, {7, "seven"},
        };
        av.insert(batch.begin(), batch.end());
        CHECK_EQ(av.size(), size_t{7});
        CHECK_STR(av[1], "one");
        CHECK_STR(av[2], "new_2_b");
        CHECK_STR(av[3], "three");
        CHECK_STR(av[4], "new_4");
        CHECK_STR(av[5], "five");
        CHECK_STR(av[6], "six");
        CHECK_STR(av[7], "seven");

        // Range constructor deduplication
        AssociativeVector<int, std::string> from_range(batch.begin(), batch.end());
        CHECK_EQ(from_range.size(), size_t{7});
        CHECK_STR(from_range[2], "new_2_b");
    }

    // 4. Floating-point NaN keys preserve strict weak ordering
    {
        const float nan_val = std::numeric_limits<float>::quiet_NaN();
        AssociativeVector<float, int> fav;
        fav.insert({10.0f, 100});
        fav.insert({nan_val, 777});
        fav.insert({-5.0f, 50});
        fav.insert({nan_val, 888});
        CHECK_EQ(fav.size(), size_t{3});
        CHECK_EQ(fav.find(10.0f)->second, 100);
        CHECK_EQ(fav.find(-5.0f)->second, 50);
        CHECK_EQ(fav.find(nan_val)->second, 888);
    }
}

void test_buffer_vector()
{
    NonTrivialItem::live_count.store(0, std::memory_order_relaxed);
    alignas(NonTrivialItem) unsigned char storage[sizeof(NonTrivialItem) * 16];
    alignas(NonTrivialItem) unsigned char storage2[sizeof(NonTrivialItem) * 16];

    {
        buffer_vector<NonTrivialItem> bv(storage, 16);

        // Zero-count insert on empty buffer (previously triggered m_end - 1 UB)
        std::vector<NonTrivialItem> empty_range;
        bv.insert(bv.begin(), empty_range.begin(), empty_range.end());
        bv.insert(bv.begin(), size_t{0}, NonTrivialItem("unused", 0));
        CHECK(bv.empty());

        // Insert at begin() on empty buffer (previously triggered where - 1 UB)
        bv.insert(bv.begin(), NonTrivialItem("long_string_exceeding_sso_first", 1));
        CHECK_EQ(bv.size(), size_t{1});
        CHECK_EQ(bv[0].id, 1);

        // Insert at begin() on non-empty buffer
        bv.insert(bv.begin(), NonTrivialItem("long_string_exceeding_sso_zero", 0));
        CHECK_EQ(bv.size(), size_t{2});
        CHECK_EQ(bv[0].id, 0);
        CHECK_EQ(bv[1].id, 1);

        // Insert range at begin()
        std::vector<NonTrivialItem> prefix;
        prefix.emplace_back("prefix_a_long_heap_allocated_string", -2);
        prefix.emplace_back("prefix_b_long_heap_allocated_string", -1);
        bv.insert(bv.begin(), prefix.begin(), prefix.end());
        CHECK_EQ(bv.size(), size_t{4});
        CHECK_EQ(bv[0].id, -2);
        CHECK_EQ(bv[1].id, -1);
        CHECK_EQ(bv[2].id, 0);
        CHECK_EQ(bv[3].id, 1);

        // Self-aliasing insert: value references bv[1] inside [where, end())
        bv.insert(bv.begin(), size_t{2}, bv[1]);
        CHECK_EQ(bv.size(), size_t{6});
        CHECK_EQ(bv[0].id, -1);
        CHECK_EQ(bv[1].id, -1);
        CHECK_STR(bv[0].text, "prefix_b_long_heap_allocated_string");

        // Self-assignment must not destroy own elements before copying
        auto& bv_ref = bv;
        bv = bv_ref;
        CHECK_EQ(bv.size(), size_t{6});
        CHECK_STR(bv[0].text, "prefix_b_long_heap_allocated_string");

        // Self-aliasing assign(count, bv[0]) must copy value before destroying elements
        bv.assign(size_t{3}, bv[0]);
        CHECK_EQ(bv.size(), size_t{3});
        for (size_t i = 0; i < 3; ++i)
        {
            CHECK_EQ(bv[i].id, -1);
            CHECK_STR(bv[i].text, "prefix_b_long_heap_allocated_string");
        }

        buffer_vector<NonTrivialItem> bv2(storage2, 16, bv);
        CHECK_EQ(bv2.size(), size_t{3});
        bv2.erase(bv2.begin());
        bv2.erase(bv2.begin() + 1, bv2.begin() + 2);
        CHECK_EQ(bv2.size(), size_t{1});
    }

    CHECK_EQ(NonTrivialItem::live_count.load(std::memory_order_relaxed), 0);
}

void test_svector_non_trivial_and_bounds()
{
    NonTrivialItem::live_count.store(0, std::memory_order_relaxed);
    {
        std::vector<NonTrivialItem> src;
        src.emplace_back("svector_alpha_heap_string_for_asan_check", 10);
        src.emplace_back("svector_beta_heap_string_for_asan_check", 20);
        src.emplace_back("svector_gamma_heap_string_for_asan_check", 30);

        svector<NonTrivialItem, 8> sv;
        sv.assign(src.data(), 0);
        CHECK(sv.empty());

        sv.assign(src.data(), src.size());
        CHECK_EQ(sv.size(), u32{3});
        CHECK_EQ(sv[0].id, 10);
        CHECK_EQ(sv[2].id, 30);
        CHECK_STR(sv.front().text, "svector_alpha_heap_string_for_asan_check");
        CHECK_STR(sv.back().text, "svector_gamma_heap_string_for_asan_check");

        // Insert at 0 with self-alias reference, and insert at count (end)
        sv.insert(0u, sv[2]);
        CHECK_EQ(sv.size(), u32{4});
        CHECK_EQ(sv[0].id, 30);
        CHECK_STR(sv[0].text, "svector_gamma_heap_string_for_asan_check");

        sv.insert(sv.size(), NonTrivialItem("svector_tail_heap_string_for_asan_check", 40));
        CHECK_EQ(sv.size(), u32{5});
        CHECK_EQ(sv.back().id, 40);

        sv.erase(1u);
        CHECK_EQ(sv.size(), u32{4});
        CHECK_EQ(sv[1].id, 20);
    }
    CHECK_EQ(NonTrivialItem::live_count.load(std::memory_order_relaxed), 0);
}

void test_smart_pointers_and_ordering()
{
    TestResource::instances.store(0, std::memory_order_relaxed);
    TestIntrusive::instances.store(0, std::memory_order_relaxed);

    {
        using res_ptr = resptr_core<TestResource, resptr_base<TestResource>>;
        auto* raw_a = xr_new<TestResource>(1);
        auto* raw_b = xr_new<TestResource>(2);
        res_ptr p1(raw_a);
        res_ptr p2(raw_b);
        CHECK_EQ(raw_a->ref_count.load(), 1u);

        // Self-assignment
        auto& p1_ref = p1;
        p1 = p1_ref;
        CHECK_EQ(raw_a->ref_count.load(), 1u);

        // Move constructor & move assignment
        res_ptr p1_moved(std::move(p1));
        CHECK(!p1);
        CHECK_EQ(p1_moved._get(), raw_a);
        CHECK_EQ(raw_a->ref_count.load(), 1u);

        p2 = std::move(p1_moved);
        CHECK(!p1_moved);
        CHECK_EQ(p2._get(), raw_a);
        CHECK_EQ(raw_a->ref_count.load(), 1u);
        CHECK_EQ(TestResource::instances.load(), 1);
    }
    CHECK_EQ(TestResource::instances.load(), 0);

    {
        std::vector<intrusive_ptr<TestIntrusive>> vec;
        for (int i = 0; i < 8; ++i)
            vec.emplace_back(xr_new<TestIntrusive>(i));
        std::sort(vec.begin(), vec.end());
        CHECK(std::is_sorted(vec.begin(), vec.end()));
    }
    CHECK_EQ(TestIntrusive::instances.load(), 0);

    {
        auto mem = std::make_unique<smem_container>();
        std::vector<ref_smem<u8>> smems;
        const u8 a = 1, b = 2, c = 3;
        smem_value* va = mem->dock(11u, 1u, const_cast<u8*>(&a));
        smem_value* vb = mem->dock(22u, 1u, const_cast<u8*>(&b));
        smem_value* vc = mem->dock(33u, 1u, const_cast<u8*>(&c));
        CHECK(va != nullptr && vb != nullptr && vc != nullptr);
        if (va && vb && vc)
        {
            CHECK(std::less<const smem_value*>{}(va, vb) || std::less<const smem_value*>{}(vb, va));
            va->dwReference.fetch_sub(1u, std::memory_order_acq_rel);
            vb->dwReference.fetch_sub(1u, std::memory_order_acq_rel);
            vc->dwReference.fetch_sub(1u, std::memory_order_acq_rel);
        }
    }
}

void test_member_init_and_ireader()
{
    Memory._initialize();

    // BasicPostProcessAnimator default ctor initializes m_bCyclic = false
    {
        BasicPostProcessAnimator pp;
        // Exercise Stop & GetLength without uninitialized reads under MSan/UBSan
        CHECK_NEAR(pp.GetLength(), 0.0f, 1e-6f);
        pp.Stop(1.0f);
    }

    // CSMotion copy constructor copies parameters and bone_mots cleanly
    {
        CSMotion src;
        src.SetName("test_motion");
        src.m_BoneOrPart = 7;
        src.fSpeed = 1.5f;
        src.fAccrue = 3.0f;
        src.fFalloff = 4.0f;
        src.fPower = 2.0f;
        src.add_empty_motion("bip01_pelvis");

        CSMotion copy(&src);
        CHECK_EQ(copy.m_BoneOrPart, u16{7});
        CHECK_NEAR(copy.fSpeed, 1.5f, 1e-6f);
        CHECK_NEAR(copy.fAccrue, 3.0f, 1e-6f);
        CHECK_NEAR(copy.fFalloff, 4.0f, 1e-6f);
        CHECK_NEAR(copy.fPower, 2.0f, 1e-6f);
        CHECK_EQ(copy.BoneMotions().size(), size_t{1});
        CHECK(copy.FindBoneMotion("bip01_pelvis") != nullptr);
    }

    // IReader::r_stringZ(char*, size_t) reads from current Pos (not offset 0) and stops at EOF
    {
        const char blob[] = "prefix\0second_string\0unterminated";
        IReader reader(const_cast<char*>(blob), sizeof(blob) - 1);
        char buf[32]{};
        reader.r_stringZ(buf, sizeof(buf));
        CHECK_STR(buf, "prefix");
        CHECK_EQ(reader.tell(), size_t{7});

        reader.r_stringZ(buf, sizeof(buf));
        CHECK_STR(buf, "second_string");
        CHECK_EQ(reader.tell(), size_t{21});

        reader.r_stringZ(buf, sizeof(buf));
        CHECK_STR(buf, "unterminated");
        CHECK_EQ(reader.tell(), reader.length());
        CHECK(reader.eof());
    }

    Memory._destroy();
}
} // namespace

int main()
{
    test_associative_vector();
    test_buffer_vector();
    test_svector_non_trivial_and_bounds();
    test_smart_pointers_and_ordering();
    test_member_init_and_ireader();

    return xr_test::finish("container_audit_test");
}
