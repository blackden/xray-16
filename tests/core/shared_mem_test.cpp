// CTest `core_shared_mem`: 1-to-1 regression tests for CRC-bucketed smem_container and ref_smem.
//  - Deduplication of identical (dwCRC, dwLength, payload) entries and atomic refcount tracking
//  - Collision handling: identical dwCRC (same and different lengths) and same-bucket distinct CRCs
//  - clean() evicts dwReference == 0 entries while preserving live entries without leaks
//  - Scale test (>= 5,000 entries across buckets) + stat_economy() + ref_smem<u8> via Memory._initialize()

#include "common/xr_test.hpp"

#include "core/xrCore.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

namespace
{
void release_ref(smem_value* v)
{
    if (v)
        v->dwReference.fetch_sub(1u, std::memory_order_acq_rel);
}

std::vector<u8> make_payload(u32 seed, size_t len)
{
    std::vector<u8> buf(len);
    u32 x = seed ^ 0x9E3779B9u;
    for (size_t i = 0; i < len; ++i)
    {
        x = x * 1664525u + 1013904223u;
        buf[i] = static_cast<u8>((x >> 24) ^ (i & 0xFFu));
    }
    return buf;
}

void test_deduplication_and_refcounting()
{
    auto container = std::make_unique<smem_container>();

    const auto payload = make_payload(42u, 64u);
    auto payload_copy = payload;
    const u32 crc = 0x12345678u;

    smem_value* v1 = container->dock(crc, static_cast<u32>(payload.size()), const_cast<u8*>(payload.data()));
    CHECK(v1 != nullptr);
    if (!v1)
        return;

    CHECK_EQ(v1->dwReference.load(std::memory_order_acquire), 1u);
    CHECK_EQ(v1->dwCRC, crc);
    CHECK_EQ(v1->dwLength, static_cast<u32>(payload.size()));
    CHECK_EQ(std::memcmp(v1->value, payload.data(), payload.size()), 0);

    smem_value* v2 = container->dock(crc, static_cast<u32>(payload_copy.size()), payload_copy.data());
    CHECK_EQ(v2, v1);
    CHECK_EQ(v1->dwReference.load(std::memory_order_acquire), 2u);

    smem_value* v3 = container->dock(crc, static_cast<u32>(payload_copy.size()), payload_copy.data());
    CHECK_EQ(v3, v1);
    CHECK_EQ(v1->dwReference.load(std::memory_order_acquire), 3u);

    release_ref(v3);
    release_ref(v2);
    release_ref(v1);
    CHECK_EQ(v1->dwReference.load(std::memory_order_acquire), 0u);

    container->clean();

    // After eviction, docking the same payload allocates a fresh entry with refcount 1.
    smem_value* v4 = container->dock(crc, static_cast<u32>(payload.size()), const_cast<u8*>(payload.data()));
    CHECK(v4 != nullptr);
    if (v4)
    {
        CHECK_EQ(v4->dwReference.load(std::memory_order_acquire), 1u);
        CHECK_EQ(std::memcmp(v4->value, payload.data(), payload.size()), 0);
        release_ref(v4);
    }
}

void test_collisions_same_and_different_lengths()
{
    auto container = std::make_unique<smem_container>();

    // 1) Identical dwCRC, identical dwLength, distinct payloads.
    constexpr u32 kSharedCrc = 0xCAFEBABEu;
    constexpr u32 kSameLen = 32u;
    std::array<std::vector<u8>, 4> same_len_payloads = {
        make_payload(101u, kSameLen),
        make_payload(102u, kSameLen),
        make_payload(103u, kSameLen),
        make_payload(104u, kSameLen),
    };
    std::array<smem_value*, 4> same_len_ptrs{};

    for (size_t i = 0; i < same_len_payloads.size(); ++i)
    {
        same_len_ptrs[i] = container->dock(kSharedCrc, kSameLen, same_len_payloads[i].data());
        CHECK(same_len_ptrs[i] != nullptr);
        if (same_len_ptrs[i])
        {
            CHECK_EQ(same_len_ptrs[i]->dwReference.load(std::memory_order_acquire), 1u);
            CHECK_EQ(std::memcmp(same_len_ptrs[i]->value, same_len_payloads[i].data(), kSameLen), 0);
        }
        for (size_t j = 0; j < i; ++j)
            CHECK(same_len_ptrs[i] != same_len_ptrs[j]);
    }

    // Re-docking each distinct payload hits its own entry.
    for (size_t i = 0; i < same_len_payloads.size(); ++i)
    {
        smem_value* hit = container->dock(kSharedCrc, kSameLen, same_len_payloads[i].data());
        CHECK_EQ(hit, same_len_ptrs[i]);
        if (hit)
        {
            CHECK_EQ(hit->dwReference.load(std::memory_order_acquire), 2u);
            release_ref(hit);
        }
    }

    // 2) Identical dwCRC, varying dwLength inserted out of length order (exercises smem_search ordering).
    const std::array<u32, 4> lengths = {64u, 16u, 48u, 8u};
    std::array<std::vector<u8>, 4> diff_len_payloads;
    std::array<smem_value*, 4> diff_len_ptrs{};
    for (size_t i = 0; i < lengths.size(); ++i)
    {
        diff_len_payloads[i] = make_payload(static_cast<u32>(200 + i), lengths[i]);
        diff_len_ptrs[i] = container->dock(kSharedCrc, lengths[i], diff_len_payloads[i].data());
        CHECK(diff_len_ptrs[i] != nullptr);
        if (diff_len_ptrs[i])
        {
            CHECK_EQ(diff_len_ptrs[i]->dwLength, lengths[i]);
            CHECK_EQ(std::memcmp(diff_len_ptrs[i]->value, diff_len_payloads[i].data(), lengths[i]), 0);
        }
        for (size_t j = 0; j < i; ++j)
            CHECK(diff_len_ptrs[i] != diff_len_ptrs[j]);
    }

    // 3) Distinct dwCRCs mapping to the exact same bucket (low 12 bits == 0x234), inserted out of CRC order.
    const std::array<u32, 4> same_bucket_crcs = {0x00050234u, 0x00010234u, 0x00030234u, 0x00020234u};
    std::array<std::vector<u8>, 4> bucket_payloads;
    std::array<smem_value*, 4> bucket_ptrs{};
    for (size_t i = 0; i < same_bucket_crcs.size(); ++i)
    {
        bucket_payloads[i] = make_payload(static_cast<u32>(300 + i), 24u);
        bucket_ptrs[i] = container->dock(same_bucket_crcs[i], 24u, bucket_payloads[i].data());
        CHECK(bucket_ptrs[i] != nullptr);
        if (bucket_ptrs[i])
            CHECK_EQ(bucket_ptrs[i]->dwCRC, same_bucket_crcs[i]);
    }

    // Drop even indices in all three groups, keep odd indices alive, then clean().
    for (size_t i = 0; i < 4; i += 2)
    {
        release_ref(same_len_ptrs[i]);
        release_ref(diff_len_ptrs[i]);
        release_ref(bucket_ptrs[i]);
    }
    container->clean();

    for (size_t i = 1; i < 4; i += 2)
    {
        smem_value* hit_same = container->dock(kSharedCrc, kSameLen, same_len_payloads[i].data());
        CHECK_EQ(hit_same, same_len_ptrs[i]);
        release_ref(hit_same);

        smem_value* hit_diff = container->dock(kSharedCrc, lengths[i], diff_len_payloads[i].data());
        CHECK_EQ(hit_diff, diff_len_ptrs[i]);
        release_ref(hit_diff);

        smem_value* hit_bucket = container->dock(same_bucket_crcs[i], 24u, bucket_payloads[i].data());
        CHECK_EQ(hit_bucket, bucket_ptrs[i]);
        release_ref(hit_bucket);

        release_ref(same_len_ptrs[i]);
        release_ref(diff_len_ptrs[i]);
        release_ref(bucket_ptrs[i]);
    }
}

void test_clean_preserves_live_entries()
{
    auto container = std::make_unique<smem_container>();

    constexpr size_t kCount = 256;
    std::vector<std::vector<u8>> payloads(kCount);
    std::vector<u32> crcs(kCount);
    std::vector<smem_value*> ptrs(kCount, nullptr);

    for (size_t i = 0; i < kCount; ++i)
    {
        payloads[i] = make_payload(static_cast<u32>(1000 + i), 40u);
        crcs[i] = static_cast<u32>((i * 2654435761u) | 1u);
        ptrs[i] = container->dock(crcs[i], 40u, payloads[i].data());
        CHECK(ptrs[i] != nullptr);
    }

    for (size_t i = 0; i < kCount; i += 2)
        release_ref(ptrs[i]);

    container->clean();

    for (size_t i = 1; i < kCount; i += 2)
    {
        smem_value* hit = container->dock(crcs[i], 40u, payloads[i].data());
        CHECK_EQ(hit, ptrs[i]);
        if (hit)
        {
            CHECK_EQ(hit->dwReference.load(std::memory_order_acquire), 2u);
            CHECK_EQ(std::memcmp(hit->value, payloads[i].data(), 40u), 0);
            release_ref(hit);
        }
        release_ref(ptrs[i]);
    }
}

void test_scale_across_buckets_and_stat_economy()
{
    auto container = std::make_unique<smem_container>();

    constexpr size_t kEntryCount = 6000;
    constexpr u32 kStride = 3733u; // coprime to 6000 for scrambled insertion order
    std::vector<std::vector<u8>> payloads(kEntryCount);
    std::vector<u32> crcs(kEntryCount);
    std::vector<smem_value*> ptrs(kEntryCount, nullptr);

    for (size_t step = 0; step < kEntryCount; ++step)
    {
        const size_t idx = (step * kStride) % kEntryCount;
        const u32 len = static_cast<u32>(64u + (idx % 5u) * 16u);
        payloads[idx] = make_payload(static_cast<u32>(5000 + idx), len);
        // Deliberately span all 4096 buckets with multiple entries per bucket.
        crcs[idx] = static_cast<u32>(((idx / 4096u + 1u) << 12) | (idx & 0xFFFu) | 0x10000000u);
        ptrs[idx] = container->dock(crcs[idx], len, payloads[idx].data());
        CHECK(ptrs[idx] != nullptr);
    }

    // Second dock pass: verify deduplication across all 6,000 entries and build positive economy.
    for (size_t idx = 0; idx < kEntryCount; ++idx)
    {
        smem_value* hit = container->dock(crcs[idx], static_cast<u32>(payloads[idx].size()), payloads[idx].data());
        CHECK_EQ(hit, ptrs[idx]);
        if (hit)
            CHECK_EQ(hit->dwReference.load(std::memory_order_acquire), 2u);
    }

    // 6,000 entries * (>=64 bytes saved - 36 overhead) minus sizeof(*container) > 0 KB.
    const size_t economy_kb = container->stat_economy();
    CHECK(economy_kb > 0u);
    CHECK(economy_kb < 100000u);

    // Drop to 0 refs on the first half, 1 ref on the second half, then clean().
    for (size_t idx = 0; idx < kEntryCount; ++idx)
    {
        release_ref(ptrs[idx]);
        if (idx < kEntryCount / 2)
            release_ref(ptrs[idx]);
    }
    container->clean();

    for (size_t idx = kEntryCount / 2; idx < kEntryCount; ++idx)
    {
        smem_value* hit = container->dock(crcs[idx], static_cast<u32>(payloads[idx].size()), payloads[idx].data());
        CHECK_EQ(hit, ptrs[idx]);
        release_ref(hit);
        release_ref(ptrs[idx]);
    }
    container->clean();
}

void test_ref_smem_with_memory_initialize()
{
    Memory._initialize();
    CHECK(g_pSharedMemoryContainer != nullptr);

    if (g_pSharedMemoryContainer)
    {
        {
            auto buf1 = make_payload(7001u, 48u);
            auto buf2 = make_payload(7002u, 48u);
            constexpr u32 kCrc = 0xDEADBEEFu;

            ref_smem<u8> a;
            ref_smem<u8> b;
            ref_smem<u8> c;

            a.create(kCrc, static_cast<u32>(buf1.size()), buf1.data());
            b.create(kCrc, static_cast<u32>(buf1.size()), buf1.data());
            c.create(kCrc, static_cast<u32>(buf2.size()), buf2.data());

            CHECK(a == b);
            CHECK(a != c);
            CHECK_EQ(*a, *b);
            CHECK_EQ(a.size(), static_cast<u32>(buf1.size()));
            CHECK_EQ(a.ref_count(), 2u);
            CHECK_EQ(c.ref_count(), 1u);
            CHECK_EQ(std::memcmp(*a, buf1.data(), buf1.size()), 0);
            CHECK_EQ(std::memcmp(*c, buf2.data(), buf2.size()), 0);

            ref_smem<u8> copy(c);
            CHECK(copy == c);
            CHECK_EQ(c.ref_count(), 2u);

            copy = a;
            CHECK(copy == a);
            CHECK_EQ(a.ref_count(), 3u);
            CHECK_EQ(c.ref_count(), 1u);

            g_pSharedMemoryContainer->clean();
            CHECK_EQ(std::memcmp(*a, buf1.data(), buf1.size()), 0);
            CHECK_EQ(std::memcmp(*c, buf2.data(), buf2.size()), 0);
        }

        // All ref_smem instances have left scope; _destroy() must clean and free cleanly under LSan.
        g_pSharedMemoryContainer->clean();
    }

    Memory._destroy();
    CHECK(g_pSharedMemoryContainer == nullptr);
}

void test_empty_container_stat_economy_no_underflow()
{
    auto container = std::make_unique<smem_container>();
    const size_t eco = container->stat_economy();
    CHECK(eco < 1000000u);
}
} // namespace

int main()
{
    test_deduplication_and_refcounting();
    test_collisions_same_and_different_lengths();
    test_clean_preserves_live_entries();
    test_scale_across_buckets_and_stat_economy();
    test_ref_smem_with_memory_initialize();
    test_empty_container_stat_economy_no_underflow();
    return xr_test::finish("core_shared_mem");
}
