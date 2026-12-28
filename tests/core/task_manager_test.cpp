#include "common/xr_test.hpp"

#include "core/xrCore.h"

#include "core/Animation/Bone.hpp"
#include "core/Animation/SkeletonMotions.hpp"
#include "core/Crypto/trivial_encryptor.h"
#include "core/Events/Notifier.h"
#include "core/FMesh.hpp"
#include "core/FS.h"
#include "core/FTimer.h"
#include "core/Threading/Lock.hpp"
#include "core/Threading/ParallelFor.hpp"
#include "core/Threading/TaskManager.hpp"
#include "core/_math.h"
#include "core/intrusive_ptr.h"
#include "core/lzhuf.h"
#include "core/xr_resource.h"
#include "core/xr_shared.h"
#include "core/xr_trims.h"
#include "core/xrsharedmem.h"
#include "math/_random.h"

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace
{
void test_concurrent_batches_and_children()
{
    CHECK(TaskScheduler != nullptr);
    if (!TaskScheduler)
        return;

    CHECK(TaskScheduler->GetWorkersCount() >= size_t{1});

    // Batch 1: 64 tasks writing distinct non-atomic outputs to verify happens-before across Wait().
    constexpr size_t kBatchSize = 64;
    std::vector<u32> outputs(kBatchSize, 0);
    std::vector<Task*> tasks;
    tasks.reserve(kBatchSize);

    for (size_t i = 0; i < kBatchSize; ++i)
    {
        tasks.push_back(&TaskManager::AddTask([&outputs, i]() { outputs[i] = static_cast<u32>(i * 7 + 13); }));
    }

    size_t mid_alloc = 0;
    size_t mid_pushed = 0;
    size_t mid_finished = 0;
    TaskScheduler->GetStats(mid_alloc, mid_pushed, mid_finished);
    CHECK(mid_alloc >= kBatchSize);
    CHECK(mid_pushed >= kBatchSize);

    for (Task* t : tasks)
        TaskScheduler->Wait(*t);

    for (size_t i = 0; i < kBatchSize; ++i)
        CHECK_EQ(outputs[i], static_cast<u32>(i * 7 + 13));

    // Batch 2: parent task with concurrent children + value-returning task.
    constexpr size_t kChildren = 16;
    std::vector<u32> child_outputs(kChildren, 0);
    u32 parent_val = 0;
    Task& parent = TaskManager::CreateTask([&parent_val]() { parent_val = 42; });
    for (size_t i = 0; i < kChildren; ++i)
    {
        TaskManager::AddTask(parent, [&child_outputs, i]() { child_outputs[i] = static_cast<u32>(i + 100); });
    }
    TaskManager::PushTask(parent);

    Task& result_task = TaskManager::AddTask([]() -> u32 { return 0x1234ABCDu; });

    TaskScheduler->Wait(parent);
    TaskScheduler->Wait(result_task);

    CHECK_EQ(parent_val, u32{42});
    for (size_t i = 0; i < kChildren; ++i)
        CHECK_EQ(child_outputs[i], static_cast<u32>(i + 100));

    const u32* data = result_task.GetData<u32>();
    CHECK(data != nullptr);
    if (data)
        CHECK_EQ(*data, u32{0x1234ABCDu});

    size_t end_alloc = 0;
    size_t end_pushed = 0;
    size_t end_finished = 0;
    TaskScheduler->GetStats(end_alloc, end_pushed, end_finished);
    CHECK(end_finished >= kBatchSize + kChildren + 2);
}

void test_chase_lev_lifo_and_fifo_steal()
{
    CHECK(TaskScheduler != nullptr);
    if (!TaskScheduler)
        return;

    // Part A: LIFO owner order while workers are paused.
    TaskScheduler->Pause(true);
    std::this_thread::sleep_for(std::chrono::milliseconds(10));

    constexpr size_t kLifoCount = 16;
    std::vector<size_t> owner_order;
    owner_order.reserve(kLifoCount);
    std::vector<Task*> lifo_tasks;
    lifo_tasks.reserve(kLifoCount);

    for (size_t i = 0; i < kLifoCount; ++i)
        lifo_tasks.push_back(&TaskManager::AddTask([&owner_order, i]() { owner_order.push_back(i); }));

    for (size_t i = 0; i < kLifoCount; ++i)
        CHECK(TaskScheduler->ExecuteOneTask());

    for (Task* t : lifo_tasks)
        TaskScheduler->Wait(*t);

    CHECK_EQ(owner_order.size(), kLifoCount);
    for (size_t i = 0; i < owner_order.size(); ++i)
        CHECK_EQ(owner_order[i], kLifoCount - 1 - i);

    // Part B: FIFO thief steal order when workers resume on a pre-filled deque.
    constexpr size_t kStealCount = 32;
    constexpr size_t kMaxWorkers = 64;
    std::array<std::vector<size_t>, kMaxWorkers> worker_logs;
    std::array<std::atomic<u32>, kStealCount> visits{};
    std::atomic<size_t> done{0};
    std::vector<Task*> steal_tasks;
    steal_tasks.reserve(kStealCount);

    for (size_t i = 0; i < kStealCount; ++i)
    {
        steal_tasks.push_back(&TaskManager::AddTask(
            [&worker_logs, &visits, &done, i]()
            {
                const size_t wid = TaskManager::GetCurrentWorkerID();
                if (wid < kMaxWorkers)
                    worker_logs[wid].push_back(i);
                visits[i].fetch_add(1, std::memory_order_relaxed);
                done.fetch_add(1, std::memory_order_release);
            }));
    }

    TaskScheduler->Pause(false);

    if (TaskScheduler->GetWorkersCount() > 1)
    {
        // Wait without calling ExecuteOneTask() so worker threads must steal from the top (FIFO).
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (done.load(std::memory_order_acquire) < kStealCount && std::chrono::steady_clock::now() < deadline)
            std::this_thread::yield();
    }

    for (Task* t : steal_tasks)
        TaskScheduler->Wait(*t);

    CHECK_EQ(done.load(std::memory_order_acquire), kStealCount);
    for (size_t i = 0; i < kStealCount; ++i)
        CHECK_EQ(visits[i].load(std::memory_order_acquire), u32{1});

    if (TaskScheduler->GetWorkersCount() > 1)
    {
        size_t stolen_count = 0;
        for (size_t wid = 1; wid < kMaxWorkers; ++wid)
        {
            const auto& log = worker_logs[wid];
            stolen_count += log.size();
            for (size_t j = 1; j < log.size(); ++j)
                CHECK(log[j] > log[j - 1]);
        }
        CHECK_EQ(stolen_count, kStealCount);
    }
}

void test_parallel_for_nested_and_grain1()
{
    constexpr size_t kItems = 2000;
    {
        std::vector<std::atomic<u32>> visits(kItems);
        xr_parallel_for(TaskRange<size_t>(0, kItems, 1),
                        [&visits](const TaskRange<size_t>& r)
                        {
                            for (size_t i = r.begin(); i < r.end(); ++i)
                                visits[i].fetch_add(1, std::memory_order_relaxed);
                        });

        for (size_t i = 0; i < kItems; ++i)
            CHECK_EQ(visits[i].load(std::memory_order_acquire), u32{1});
    }

    // Nested xr_parallel_for: 40 x 50 = 2000 cells, grain = 1 at both levels.
    constexpr size_t kOuter = 40;
    constexpr size_t kInner = 50;
    {
        std::vector<std::atomic<u32>> visits(kOuter * kInner);
        xr_parallel_for(TaskRange<size_t>(0, kOuter, 1),
                        [&visits](const TaskRange<size_t>& outer)
                        {
                            for (size_t y = outer.begin(); y < outer.end(); ++y)
                            {
                                xr_parallel_for(TaskRange<size_t>(0, kInner, 1),
                                                [&visits, y](const TaskRange<size_t>& inner)
                                                {
                                                    for (size_t x = inner.begin(); x < inner.end(); ++x)
                                                        visits[y * kInner + x].fetch_add(1, std::memory_order_relaxed);
                                                });
                            }
                        });

        for (size_t i = 0; i < kOuter * kInner; ++i)
            CHECK_EQ(visits[i].load(std::memory_order_acquire), u32{1});
    }
}

std::atomic<u32> g_stateless_hits{0};

void test_stateless_empty_lambda_task()
{
    g_stateless_hits.store(0, std::memory_order_relaxed);

    auto void_fn = []() { g_stateless_hits.fetch_add(1, std::memory_order_relaxed); };
    auto aware_fn = [](Task&) { g_stateless_hits.fetch_add(1, std::memory_order_relaxed); };
    auto value_fn = []() -> u32 { return 0xCAFEBABEu; };

    static_assert(std::is_empty_v<decltype(void_fn)> && std::is_trivially_copyable_v<decltype(void_fn)>);
    static_assert(std::is_empty_v<decltype(aware_fn)> && std::is_trivially_copyable_v<decltype(aware_fn)>);
    static_assert(std::is_empty_v<decltype(value_fn)> && std::is_trivially_copyable_v<decltype(value_fn)>);

    Task& t1 = TaskManager::AddTask(void_fn);
    Task& t2 = TaskManager::AddTask(aware_fn);
    Task& t3 = TaskManager::AddTask(value_fn);

    TaskScheduler->Wait(t1);
    TaskScheduler->Wait(t2);
    TaskScheduler->Wait(t3);

    CHECK_EQ(g_stateless_hits.load(std::memory_order_acquire), u32{2});
    const u32* data = t3.GetData<u32>();
    CHECK(data != nullptr);
    if (data)
        CHECK_EQ(*data, u32{0xCAFEBABEu});
}

void test_crandom_determinism_and_concurrency()
{
    constexpr std::array<s32, 5> kExpectedSeed1 = {41, 18467, 6334, 26500, 19169};

    CRandom rng(1);
    for (s32 expected : kExpectedSeed1)
        CHECK_EQ(rng.randI(), expected);

    rng.seed(1);
    for (s32 expected : kExpectedSeed1)
        CHECK_EQ(rng.randI(), expected);

    CRandom copy_ctor(rng);
    CRandom copy_assign(99);
    copy_assign = rng;
    CHECK_EQ(copy_ctor.randI(), copy_assign.randI());

    constexpr size_t kThreads = 8;
    constexpr size_t kItersPerThread = 4096;
    CRandom shared(12345);
    std::array<size_t, kThreads> out_of_range{};
    std::array<size_t, kThreads> counts{};
    std::vector<std::thread> threads;
    threads.reserve(kThreads);

    for (size_t tid = 0; tid < kThreads; ++tid)
    {
        threads.emplace_back(
            [&shared, &out_of_range, &counts, tid]()
            {
                size_t bad = 0;
                for (size_t i = 0; i < kItersPerThread; ++i)
                {
                    const s32 v = shared.randI();
                    if (v < 0 || v > shared.maxI())
                        ++bad;
                }
                out_of_range[tid] = bad;
                counts[tid] = kItersPerThread;
            });
    }

    for (std::thread& t : threads)
        t.join();

    size_t total = 0;
    for (size_t tid = 0; tid < kThreads; ++tid)
    {
        CHECK_EQ(out_of_range[tid], size_t{0});
        total += counts[tid];
    }
    CHECK_EQ(total, kThreads * kItersPerThread);
}

void test_shared_str_concurrent_refcount()
{
    constexpr size_t kThreads = 8;
    constexpr size_t kItersPerThread = 4096;
    const shared_str base("tsan_shared_str_probe");
    std::array<size_t, kThreads> ok_counts{};
    std::vector<std::thread> threads;
    threads.reserve(kThreads);

    for (size_t tid = 0; tid < kThreads; ++tid)
    {
        threads.emplace_back(
            [&base, &ok_counts, tid]()
            {
                size_t ok = 0;
                for (size_t i = 0; i < kItersPerThread; ++i)
                {
                    shared_str local_copy(base);
                    shared_str docked("tsan_shared_str_probe");
                    if (local_copy == docked)
                        ++ok;
                    local_copy = nullptr;
                }
                ok_counts[tid] = ok;
            });
    }

    for (std::thread& t : threads)
        t.join();

    for (size_t tid = 0; tid < kThreads; ++tid)
        CHECK_EQ(ok_counts[tid], kItersPerThread);
    CHECK(base.equal(shared_str("tsan_shared_str_probe")));
}

void test_shared_str_dock_vs_clean_race()
{
    CHECK(g_pStringContainer != nullptr);
    if (!g_pStringContainer)
        return;

    constexpr size_t kWorkers = 4;
    constexpr size_t kItersPerThread = 4096;
    static constexpr std::array<const char*, 8> kHotKeys = {
        "dock_clean_hot_0", "dock_clean_hot_1", "dock_clean_hot_2", "dock_clean_hot_3",
        "dock_clean_hot_4", "dock_clean_hot_5", "dock_clean_hot_6", "dock_clean_hot_7",
    };

    std::atomic<bool> workers_done{false};
    std::array<size_t, kWorkers> ok_counts{};
    std::vector<std::thread> workers;
    workers.reserve(kWorkers);

    std::thread cleaner(
        [&workers_done]()
        {
            while (!workers_done.load(std::memory_order_acquire))
            {
                g_pStringContainer->clean();
                std::this_thread::sleep_for(std::chrono::microseconds(200));
            }
        });

    for (size_t tid = 0; tid < kWorkers; ++tid)
    {
        workers.emplace_back(
            [&ok_counts, tid]()
            {
                size_t ok = 0;
                char unique_buf[64];
                for (size_t i = 0; i < kItersPerThread; ++i)
                {
                    const int len = std::snprintf(unique_buf, sizeof(unique_buf), "dock_clean_u_%zu_%zu", tid, i);
                    const std::string_view expected_unique =
                        len > 0 ? std::string_view(unique_buf, static_cast<size_t>(len)) : std::string_view{};
                    const char* hot_cstr = kHotKeys[(tid + i) % kHotKeys.size()];
                    const std::string_view expected_hot(hot_cstr);

                    bool iter_ok = true;
                    {
                        shared_str s_unique(unique_buf);
                        shared_str s_hot(hot_cstr);

                        if (!s_unique.c_str() || std::string_view(s_unique.c_str()) != expected_unique)
                            iter_ok = false;
                        if (!s_hot.c_str() || std::string_view(s_hot.c_str()) != expected_hot)
                            iter_ok = false;

                        s_hot = s_hot.c_str();
                        if (!s_hot.c_str() || std::string_view(s_hot.c_str()) != expected_hot)
                            iter_ok = false;
                    }
                    if (iter_ok)
                        ++ok;
                }
                ok_counts[tid] = ok;
            });
    }

    for (std::thread& w : workers)
        w.join();
    workers_done.store(true, std::memory_order_release);
    cleaner.join();

    for (size_t tid = 0; tid < kWorkers; ++tid)
        CHECK_EQ(ok_counts[tid], kItersPerThread);

    shared_str probe("dock_clean_probe");
    probe = probe.c_str();
    CHECK(probe.c_str() != nullptr);
    if (probe.c_str())
        CHECK_EQ(std::string_view(probe.c_str()), std::string_view("dock_clean_probe"));
    probe = nullptr;
    g_pStringContainer->clean();
}

void test_repeated_shutdown_stress()
{
    TaskScheduler = nullptr;
    for (int cycle = 0; cycle < 50; ++cycle)
    {
        TaskScheduler = xr_make_unique<TaskManager>();
        TaskScheduler->SpawnThreads();

        constexpr size_t kParents = 8;
        constexpr size_t kChildrenPerParent = 4;
        std::atomic<u32> executed{0};
        for (size_t p = 0; p < kParents; ++p)
        {
            Task& parent = TaskManager::CreateTask([&executed]() { executed.fetch_add(1, std::memory_order_relaxed); });
            for (size_t c = 0; c < kChildrenPerParent; ++c)
                TaskManager::AddTask(parent, [&executed]() { executed.fetch_add(1, std::memory_order_relaxed); });
            TaskManager::PushTask(parent);
        }

        TaskScheduler->Drain();
        CHECK_EQ(executed.load(std::memory_order_acquire), u32(kParents * (1 + kChildrenPerParent)));
        TaskScheduler->Shutdown();
        TaskScheduler->Shutdown(); // idempotent
        TaskScheduler = nullptr;
    }

    // Restore default scheduler for clean Core._destroy().
    TaskScheduler = xr_make_unique<TaskManager>();
    TaskScheduler->SpawnThreads();
}

struct TestResource : public xr_resource
{
    using Ptr = resptr_core<TestResource, resptr_base<TestResource>>;

    std::atomic<int>* live{nullptr};
    Ptr child;

    explicit TestResource(std::atomic<int>* live_counter) noexcept : live(live_counter)
    {
        if (live)
            live->fetch_add(1, std::memory_order_relaxed);
    }

    TestResource(const TestResource& rhs) noexcept : xr_resource(rhs), live(rhs.live), child(rhs.child)
    {
        if (live)
            live->fetch_add(1, std::memory_order_relaxed);
    }
    TestResource& operator=(const TestResource& rhs)
    {
        if (this == &rhs)
            return *this;
        xr_resource::operator=(rhs);
        child = rhs.child;
        return *this;
    }

    ~TestResource() override
    {
        if (live)
            live->fetch_sub(1, std::memory_order_acq_rel);
    }
};

void test_resptr_concurrent_copy_and_drop()
{
    std::atomic<int> live{0};

    {
        TestResource::Ptr p1(xr_new<TestResource>(&live));
        CHECK_EQ(live.load(std::memory_order_acquire), 1);
        CHECK_EQ(p1->ref_count.load(std::memory_order_acquire), u32{1});

        // Copy constructor of xr_resource MUST initialize ref_count to 0, not copy source ref_count.
        TestResource::Ptr p1_alias(p1);
        CHECK_EQ(p1->ref_count.load(std::memory_order_acquire), u32{2});
        {
            TestResource copied(*p1);
            CHECK_EQ(copied.ref_count.load(std::memory_order_acquire), u32{0});
            CHECK_EQ(live.load(std::memory_order_acquire), 2);
        }
        CHECK_EQ(live.load(std::memory_order_acquire), 1);

        // Copy assignment of xr_resource MUST preserve destination ref_count.
        TestResource::Ptr p2(xr_new<TestResource>(&live));
        CHECK_EQ(p2->ref_count.load(std::memory_order_acquire), u32{1});
        *p2 = *p1;
        CHECK_EQ(p2->ref_count.load(std::memory_order_acquire), u32{1});
        CHECK_EQ(p1->ref_count.load(std::memory_order_acquire), u32{2});

        // Self-assignment via reference alias.
        auto& p1_ref = p1;
        p1 = p1_ref;
        CHECK_EQ(p1._get(), p1_alias._get());
        CHECK_EQ(p1->ref_count.load(std::memory_order_acquire), u32{2});

        // Child-replaces-parent: rhs must be acquired before old root is released.
        TestResource::Ptr root(xr_new<TestResource>(&live));
        root->child = TestResource::Ptr(xr_new<TestResource>(&live));
        CHECK_EQ(live.load(std::memory_order_acquire), 4);
        root = root->child;
        CHECK_EQ(live.load(std::memory_order_acquire), 3);
        CHECK(root._get() != nullptr);
        if (root._get())
            CHECK_EQ(root->ref_count.load(std::memory_order_acquire), u32{1});
    }
    CHECK_EQ(live.load(std::memory_order_acquire), 0);

    // 4 threads x 4096 iterations concurrently copying/assigning/dropping shared xr_resource.
    constexpr size_t kThreads = 4;
    constexpr size_t kIters = 4096;
    {
        TestResource::Ptr shared_res(xr_new<TestResource>(&live));
        std::array<size_t, kThreads> ok_counts{};
        std::vector<std::thread> workers;
        workers.reserve(kThreads);

        for (size_t tid = 0; tid < kThreads; ++tid)
        {
            workers.emplace_back(
                [&shared_res, &ok_counts, tid]()
                {
                    size_t ok = 0;
                    for (size_t i = 0; i < kIters; ++i)
                    {
                        TestResource::Ptr a(shared_res);
                        TestResource::Ptr b(a);
                        auto& a_ref = a;
                        a = a_ref;
                        b = a;
                        TestResource::Ptr temp(xr_new<TestResource>(shared_res->live));
                        temp = shared_res;
                        if (a._get() == shared_res._get() && b._get() == shared_res._get() &&
                            temp._get() == shared_res._get())
                        {
                            ++ok;
                        }
                    }
                    ok_counts[tid] = ok;
                });
        }

        for (std::thread& w : workers)
            w.join();
        for (size_t tid = 0; tid < kThreads; ++tid)
            CHECK_EQ(ok_counts[tid], kIters);
        CHECK_EQ(shared_res->ref_count.load(std::memory_order_acquire), u32{1});
    }
    CHECK_EQ(live.load(std::memory_order_acquire), 0);
}

void test_smem_dock_vs_clean_race()
{
    static_assert(sizeof(smem_value) == 16);
    static_assert(offsetof(smem_value, value) == 16);
    CHECK_EQ(sizeof(smem_value), size_t{16});
    CHECK_EQ(offsetof(smem_value, value), size_t{16});

    CHECK(g_pSharedMemoryContainer != nullptr);
    if (!g_pSharedMemoryContainer)
        return;

#ifndef DEBUG
    CHECK(g_pSharedMemoryContainer->dock(1u, 0u, nullptr) == nullptr);
#endif

    // Single-threaded ref_smem<u32>::create & clean() eviction verification.
    {
        constexpr std::array<u32, 4> kProbeData = {0x11111111u, 0x22222222u, 0x33333333u, 0x44444444u};
        u32 probe_crc = crc32(kProbeData.data(), static_cast<u32>(kProbeData.size() * sizeof(u32)));
        if (probe_crc == 0u)
            probe_crc = 1u;

        {
            ref_smem<u32> r;
            r.create(probe_crc, static_cast<u32>(kProbeData.size()), const_cast<u32*>(kProbeData.data()));
            CHECK_EQ(r.ref_count(), u32{1});
            CHECK_EQ(r.size(), u32{4});
            CHECK(*r != nullptr);
            if (*r)
                CHECK_EQ(std::memcmp(*r, kProbeData.data(), sizeof(kProbeData)), 0);

            ref_smem<u32> r_copy(r);
            CHECK_EQ(r.ref_count(), u32{2});
            auto& r_alias = r;
            r = r_alias;
            CHECK_EQ(r.ref_count(), u32{2});
        }
        g_pSharedMemoryContainer->clean();

        // Re-docking after clean() must yield a fresh entry with ref_count() == 1.
        ref_smem<u32> r_after;
        r_after.create(probe_crc, static_cast<u32>(kProbeData.size()), const_cast<u32*>(kProbeData.data()));
        CHECK_EQ(r_after.ref_count(), u32{1});
    }
    g_pSharedMemoryContainer->clean();

    // 4 worker threads x 4096 iterations vs concurrent clean() every 200 us.
    constexpr size_t kWorkers = 4;
    constexpr size_t kIters = 4096;
    constexpr size_t kWords = 4;
    constexpr size_t kHotCount = 8;

    std::array<std::array<u32, kWords>, kHotCount> hot_payloads{};
    std::array<u32, kHotCount> hot_crcs{};
    for (size_t h = 0; h < kHotCount; ++h)
    {
        for (size_t w = 0; w < kWords; ++w)
            hot_payloads[h][w] = static_cast<u32>(0xA5000000u + (h << 8) + w);
        u32 c = crc32(hot_payloads[h].data(), static_cast<u32>(kWords * sizeof(u32)));
        hot_crcs[h] = (c != 0u) ? c : 1u;
    }

    std::atomic<bool> workers_done{false};
    std::array<size_t, kWorkers> ok_counts{};
    std::vector<std::thread> workers;
    workers.reserve(kWorkers);

    std::thread cleaner(
        [&workers_done]()
        {
            while (!workers_done.load(std::memory_order_acquire))
            {
                g_pSharedMemoryContainer->clean();
                std::this_thread::sleep_for(std::chrono::microseconds(200));
            }
        });

    for (size_t tid = 0; tid < kWorkers; ++tid)
    {
        workers.emplace_back(
            [&hot_payloads, &hot_crcs, &ok_counts, tid]()
            {
                size_t ok = 0;
                for (size_t i = 0; i < kIters; ++i)
                {
                    const size_t h = (tid + i) % kHotCount;
                    std::array<u32, kWords> uniq_payload = {
                        static_cast<u32>(tid + 1u),
                        static_cast<u32>(i + 1u),
                        static_cast<u32>((tid * 131u) ^ i),
                        static_cast<u32>(0x5A5A0000u + i),
                    };
                    u32 uniq_crc = crc32(uniq_payload.data(), static_cast<u32>(kWords * sizeof(u32)));
                    if (uniq_crc == 0u)
                        uniq_crc = 1u;

                    bool iter_ok = true;
                    {
                        ref_smem<u32> s_hot;
                        s_hot.create(hot_crcs[h], static_cast<u32>(kWords), hot_payloads[h].data());

                        ref_smem<u32> s_uniq;
                        s_uniq.create(uniq_crc, static_cast<u32>(kWords), uniq_payload.data());

                        ref_smem<u32> s_copy(s_hot);
                        auto& s_hot_alias = s_hot;
                        s_hot = s_hot_alias;

                        if (!*s_hot || s_hot.size() != kWords ||
                            std::memcmp(*s_hot, hot_payloads[h].data(), kWords * sizeof(u32)) != 0)
                        {
                            iter_ok = false;
                        }
                        if (!*s_copy || *s_copy != *s_hot)
                            iter_ok = false;
                        if (!*s_uniq || s_uniq.size() != kWords ||
                            std::memcmp(*s_uniq, uniq_payload.data(), kWords * sizeof(u32)) != 0)
                        {
                            iter_ok = false;
                        }
                    }
                    if (iter_ok)
                        ++ok;
                }
                ok_counts[tid] = ok;
            });
    }

    for (std::thread& w : workers)
        w.join();
    workers_done.store(true, std::memory_order_release);
    cleaner.join();

    for (size_t tid = 0; tid < kWorkers; ++tid)
        CHECK_EQ(ok_counts[tid], kIters);

    g_pSharedMemoryContainer->clean();
}

struct TestIntrusiveCustomBase : public intrusive_base
{
    std::atomic<int>* release_calls{nullptr};

    template <typename T> void release(T* object) XR_NOEXCEPT
    {
        if (release_calls)
            release_calls->fetch_add(1, std::memory_order_acq_rel);
        xr_delete(object);
    }

    using intrusive_base::release;
};

struct TestIntrusiveHolder;

struct TestIntrusiveNode : public TestIntrusiveCustomBase
{
    std::atomic<int>* live{nullptr};
    TestIntrusiveHolder* holder{nullptr};

    TestIntrusiveNode(std::atomic<int>* live_counter, std::atomic<int>* release_counter) noexcept : live(live_counter)
    {
        release_calls = release_counter;
        if (live)
            live->fetch_add(1, std::memory_order_relaxed);
    }

    ~TestIntrusiveNode();
};

using TestIntrusivePtr = intrusive_ptr<TestIntrusiveNode, TestIntrusiveCustomBase>;

struct TestIntrusiveHolder
{
    TestIntrusivePtr child;
};

TestIntrusiveNode::~TestIntrusiveNode()
{
    xr_delete(holder);
    if (live)
        live->fetch_sub(1, std::memory_order_acq_rel);
}

void test_intrusive_ptr_self_assign_and_mt()
{
    std::atomic<int> live{0};
    std::atomic<int> releases{0};

    {
        TestIntrusivePtr p(xr_new<TestIntrusiveNode>(&live, &releases));
        CHECK_EQ(live.load(std::memory_order_acquire), 1);
        CHECK_EQ(releases.load(std::memory_order_acquire), 0);

        // Copy, raw pointer, and move self-assignment must NOT invoke release(T*) or free the node.
        auto& p_alias = p;
        p = p_alias;
        p = const_cast<TestIntrusiveNode*>(p.get());
        p = std::move(p_alias);
        CHECK(static_cast<bool>(p));
        CHECK_EQ(live.load(std::memory_order_acquire), 1);
        CHECK_EQ(releases.load(std::memory_order_acquire), 0);

        // Nested child replacement (copy): p = p->holder->child.
        p->holder = xr_new<TestIntrusiveHolder>();
        p->holder->child = TestIntrusivePtr(xr_new<TestIntrusiveNode>(&live, &releases));
        CHECK_EQ(live.load(std::memory_order_acquire), 2);
        p = p->holder->child;
        CHECK_EQ(live.load(std::memory_order_acquire), 1);
        CHECK_EQ(releases.load(std::memory_order_acquire), 1);
        CHECK(static_cast<bool>(p));

        // Nested child replacement (move): p = std::move(p->holder->child).
        p->holder = xr_new<TestIntrusiveHolder>();
        p->holder->child = TestIntrusivePtr(xr_new<TestIntrusiveNode>(&live, &releases));
        CHECK_EQ(live.load(std::memory_order_acquire), 2);
        p = std::move(p->holder->child);
        CHECK_EQ(live.load(std::memory_order_acquire), 1);
        CHECK_EQ(releases.load(std::memory_order_acquire), 2);
        CHECK(static_cast<bool>(p));
    }
    CHECK_EQ(live.load(std::memory_order_acquire), 0);
    CHECK_EQ(releases.load(std::memory_order_acquire), 3);

    // 4 threads x 4096 iterations concurrently copying/assigning/moving/dropping.
    constexpr size_t kThreads = 4;
    constexpr size_t kIters = 4096;
    releases.store(0, std::memory_order_relaxed);
    {
        TestIntrusivePtr shared_node(xr_new<TestIntrusiveNode>(&live, &releases));
        std::array<size_t, kThreads> ok_counts{};
        std::vector<std::thread> workers;
        workers.reserve(kThreads);

        for (size_t tid = 0; tid < kThreads; ++tid)
        {
            workers.emplace_back(
                [&shared_node, &live, &releases, &ok_counts, tid]()
                {
                    size_t ok = 0;
                    for (size_t i = 0; i < kIters; ++i)
                    {
                        TestIntrusivePtr a(shared_node);
                        TestIntrusivePtr b(a);
                        auto& a_alias = a;
                        a = a_alias;
                        b = std::move(a);
                        TestIntrusivePtr c(xr_new<TestIntrusiveNode>(&live, &releases));
                        auto& c_alias = c;
                        c = std::move(c_alias);
                        c = shared_node;
                        if (b.get() == shared_node.get() && c.get() == shared_node.get())
                            ++ok;
                    }
                    ok_counts[tid] = ok;
                });
        }

        for (std::thread& w : workers)
            w.join();
        for (size_t tid = 0; tid < kThreads; ++tid)
            CHECK_EQ(ok_counts[tid], kIters);
        CHECK_EQ(live.load(std::memory_order_acquire), 1);
    }
    CHECK_EQ(live.load(std::memory_order_acquire), 0);
    CHECK_EQ(releases.load(std::memory_order_acquire), static_cast<int>(kThreads * kIters + 1));
}

struct TestSharedItem : public shared_value
{
    u32 payload{0};
};

void test_shared_container_and_motions_mt()
{
    // Part A: shared_container + shared_item.
    {
        shared_container<TestSharedItem> container;

        TestSharedItem* docked = container.dock(shared_str("probe"),
                                                [](const shared_str&, TestSharedItem* item)
                                                {
                                                    item->payload = 42u;
                                                    return true;
                                                });
        CHECK(docked != nullptr);
        if (docked)
        {
            CHECK_EQ(docked->m_ref_cnt.load(std::memory_order_acquire), u32{1});
            CHECK_EQ(docked->payload, u32{42});
            docked->m_ref_cnt.fetch_sub(1u, std::memory_order_acq_rel);
        }

        TestSharedItem* failed =
            container.dock(shared_str("rejected"), [](const shared_str&, TestSharedItem*) { return false; });
        CHECK(failed == nullptr);
        container.clean(false);

        {
            shared_item<TestSharedItem> item;
            item.create(shared_str("item_probe"), &container,
                        [](const shared_str&, TestSharedItem* v)
                        {
                            v->payload = 99u;
                            return true;
                        });
            CHECK(item.get_value() != nullptr);
            if (item.get_value())
            {
                CHECK_EQ(item.get_value()->m_ref_cnt.load(std::memory_order_acquire), u32{1});
                CHECK_EQ(item.get_value()->payload, u32{99});
            }
        }
        container.clean(false);

        constexpr size_t kWorkers = 4;
        constexpr size_t kIters = 2048;
        static constexpr std::array<const char*, 6> kHotKeys = {
            "sc_hot_0", "sc_hot_1", "sc_hot_2", "sc_hot_3", "sc_hot_4", "sc_hot_5",
        };

        std::atomic<bool> workers_done{false};
        std::array<size_t, kWorkers> ok_counts{};
        std::vector<std::thread> workers;
        workers.reserve(kWorkers);

        std::thread cleaner(
            [&container, &workers_done]()
            {
                while (!workers_done.load(std::memory_order_acquire))
                {
                    container.clean(false);
                    std::this_thread::sleep_for(std::chrono::microseconds(200));
                }
            });

        for (size_t tid = 0; tid < kWorkers; ++tid)
        {
            workers.emplace_back(
                [&container, &ok_counts, tid]()
                {
                    size_t ok = 0;
                    char key_buf[64];
                    for (size_t i = 0; i < kIters; ++i)
                    {
                        std::snprintf(key_buf, sizeof(key_buf), "sc_uniq_%zu_%zu", tid, i);
                        const shared_str hot_key(kHotKeys[(tid + i) % kHotKeys.size()]);
                        const shared_str uniq_key(key_buf);
                        const u32 expected_uniq = static_cast<u32>((tid << 16) ^ i);

                        shared_item<TestSharedItem> hot_item;
                        hot_item.create(hot_key, &container,
                                        [](const shared_str&, TestSharedItem* v)
                                        {
                                            v->payload = 777u;
                                            return true;
                                        });
                        shared_item<TestSharedItem> hot_copy(hot_item);

                        shared_item<TestSharedItem> uniq_item;
                        uniq_item.create(uniq_key, &container,
                                         [expected_uniq](const shared_str&, TestSharedItem* v)
                                         {
                                             v->payload = expected_uniq;
                                             return true;
                                         });

                        if (hot_item.get_value() && hot_copy.get_value() == hot_item.get_value() &&
                            hot_item.get_value()->payload == 777u && uniq_item.get_value() &&
                            uniq_item.get_value()->payload == expected_uniq)
                        {
                            ++ok;
                        }
                    }
                    ok_counts[tid] = ok;
                });
        }

        for (std::thread& w : workers)
            w.join();
        workers_done.store(true, std::memory_order_release);
        cleaner.join();

        for (size_t tid = 0; tid < kWorkers; ++tid)
            CHECK_EQ(ok_counts[tid], kIters);

        container.clean(false);
    }

    // Part B: motions_container + shared_motions with minimal in-memory OGF buffer.
    {
        CBoneData* root_bone = xr_new<CBoneData>(u16{0});
        root_bone->SetParentID(BI_NONE);
        root_bone->name = "root";
        vecBones bones;
        bones.push_back(root_bone);

        struct BonesGuard
        {
            vecBones& ref;
            ~BonesGuard()
            {
                for (CBoneData* b : ref)
                    xr_delete(b);
            }
        } bones_guard{bones};

        CMemoryWriter ogf_writer;
        // OGF_S_SMPARAMS
        ogf_writer.open_chunk(OGF_S_SMPARAMS);
        ogf_writer.w_u16(xrOGF_SMParamsVersion);
        ogf_writer.w_u16(1); // part_count
        ogf_writer.w_stringZ("default");
        ogf_writer.w_u16(1); // bone count in part
        ogf_writer.w_stringZ("root");
        ogf_writer.w_u32(0); // m_idx
        ogf_writer.w_u16(1); // mot_count
        ogf_writer.w_stringZ("idle");
        ogf_writer.w_u32(0); // dwFlags (cycle)
        ogf_writer.w_u16(0); // bone_or_part
        ogf_writer.w_u16(0); // motion
        ogf_writer.w_float(1.0f);
        ogf_writer.w_float(1.0f);
        ogf_writer.w_float(1.0f); // accrue
        ogf_writer.w_float(0.5f); // falloff (< accrue)
        ogf_writer.w_u32(0);      // marks count (version >= 4)
        ogf_writer.close_chunk();

        // OGF_S_MOTIONS
        ogf_writer.open_chunk(OGF_S_MOTIONS);
        u32 dwCNT = 1;
        ogf_writer.w_chunk(0, &dwCNT, sizeof(dwCNT));
        ogf_writer.open_chunk(1); // m_idx + 1
        ogf_writer.w_stringZ("idle");
        constexpr u32 kKeyCount = 2;
        ogf_writer.w_u32(kKeyCount);
        ogf_writer.w_u8(0); // rotation keys present, translation keys absent
        std::array<CKeyQR, kKeyCount> rot_keys{CKeyQR{0, 0, 0, 32767}, CKeyQR{128, 0, 0, 32766}};
        u32 crc_q = crc32(rot_keys.data(), static_cast<u32>(sizeof(rot_keys)));
        if (crc_q == 0u)
            crc_q = 1u;
        ogf_writer.w_u32(crc_q);
        ogf_writer.w(rot_keys.data(), sizeof(rot_keys));
        ogf_writer.w_fvector3(Fvector{0.f, 0.f, 0.f});
        ogf_writer.close_chunk();
        ogf_writer.close_chunk();

        motions_container local_motions;
        struct MotionsContainerGuard
        {
            motions_container* prev;
            explicit MotionsContainerGuard(motions_container* active) : prev(g_pMotionsContainer)
            {
                g_pMotionsContainer = active;
            }
            ~MotionsContainerGuard()
            {
                if (g_pMotionsContainer)
                    g_pMotionsContainer->clean(true);
                g_pMotionsContainer = prev;
            }
        } motions_guard(&local_motions);

        u8* const ogf_bytes = ogf_writer.pointer();
        const size_t ogf_size = ogf_writer.size();

        {
            IReader probe_reader(ogf_bytes, ogf_size);
            motions_value* mv = g_pMotionsContainer->dock(shared_str("mot_probe"), &probe_reader, &bones);
            CHECK(mv != nullptr);
            if (mv)
            {
                CHECK_EQ(mv->m_dwReference.load(std::memory_order_acquire), u32{1});
                CHECK(mv->bone_motions(shared_str("root")) != nullptr);
                // Cache hit with nullptr data must succeed and increment m_dwReference.
                motions_value* mv_hit = g_pMotionsContainer->dock(shared_str("mot_probe"), nullptr, &bones);
                CHECK(mv_hit == mv);
                CHECK_EQ(mv->m_dwReference.load(std::memory_order_acquire), u32{2});
                mv->m_dwReference.fetch_sub(2u, std::memory_order_acq_rel);
            }
            g_pMotionsContainer->clean(false);
            CHECK(!g_pMotionsContainer->has(shared_str("mot_probe")));
        }

#ifndef DEBUG
        CHECK(g_pMotionsContainer->dock(shared_str("missing_key"), nullptr, &bones) == nullptr);
#endif

        constexpr size_t kWorkers = 4;
        constexpr size_t kIters = 512;
        static constexpr std::array<const char*, 4> kHotMotionKeys = {
            "mot_hot_0",
            "mot_hot_1",
            "mot_hot_2",
            "mot_hot_3",
        };

        std::atomic<bool> workers_done{false};
        std::array<size_t, kWorkers> ok_counts{};
        std::vector<std::thread> workers;
        workers.reserve(kWorkers);

        std::thread cleaner(
            [&workers_done]()
            {
                while (!workers_done.load(std::memory_order_acquire))
                {
                    g_pMotionsContainer->clean(false);
                    (void)g_pMotionsContainer->has(shared_str("mot_hot_0"));
                    std::this_thread::sleep_for(std::chrono::microseconds(200));
                }
            });

        for (size_t tid = 0; tid < kWorkers; ++tid)
        {
            workers.emplace_back(
                [ogf_bytes, ogf_size, &bones, &ok_counts, tid]()
                {
                    size_t ok = 0;
                    char key_buf[64];
                    for (size_t i = 0; i < kIters; ++i)
                    {
                        std::snprintf(key_buf, sizeof(key_buf), "mot_u_%zu_%zu", tid, i);
                        const shared_str hot_key(kHotMotionKeys[(tid + i) % kHotMotionKeys.size()]);
                        const shared_str uniq_key(key_buf);

                        // Each worker constructs its own local IReader over the shared read-only bytes.
                        IReader hot_reader(ogf_bytes, ogf_size);
                        IReader uniq_reader(ogf_bytes, ogf_size);

                        shared_motions sm_hot;
                        const bool hot_ok = sm_hot.create(hot_key, &hot_reader, &bones);
                        shared_motions sm_copy(sm_hot);

                        shared_motions sm_uniq;
                        const bool uniq_ok = sm_uniq.create(uniq_key, &uniq_reader, &bones);

                        if (hot_ok && uniq_ok && sm_copy == sm_hot && sm_hot.bone_motions(shared_str("root")) &&
                            sm_uniq.bone_motions(shared_str("root")))
                        {
                            ++ok;
                        }
                    }
                    ok_counts[tid] = ok;
                });
        }

        for (std::thread& w : workers)
            w.join();
        workers_done.store(true, std::memory_order_release);
        cleaner.join();

        for (size_t tid = 0; tid < kWorkers; ++tid)
            CHECK_EQ(ok_counts[tid], kIters);

        g_pMotionsContainer->clean(false);
    }
    if (g_pSharedMemoryContainer)
        g_pSharedMemoryContainer->clean();
}

void test_core_cat_a_concurrency_fixes()
{
    // 1. CPU::QPC() across 4 threads concurrently with CPU::qpc_counter.exchange(0u).
    {
        constexpr size_t kThreads = 4;
        constexpr size_t kIters = 4096;
        (void)CPU::qpc_counter.exchange(0u, std::memory_order_relaxed);

        std::atomic<size_t> active_workers{kThreads};
        std::vector<std::thread> workers;
        workers.reserve(kThreads);

        for (size_t tid = 0; tid < kThreads; ++tid)
        {
            workers.emplace_back(
                [&active_workers]()
                {
                    for (size_t i = 0; i < kIters; ++i)
                        (void)CPU::QPC();
                    active_workers.fetch_sub(1, std::memory_order_release);
                });
        }

        u64 exchanged_sum = 0;
        while (active_workers.load(std::memory_order_acquire) > 0)
        {
            exchanged_sum += CPU::qpc_counter.exchange(0u, std::memory_order_relaxed);
            std::this_thread::yield();
        }
        for (std::thread& w : workers)
            w.join();
        exchanged_sum += CPU::qpc_counter.exchange(0u, std::memory_order_relaxed);
        CHECK_EQ(exchanged_sum, static_cast<u64>(kThreads * kIters));
    }

    // 2. Stateless _compressLZ / _decompressLZ (LzHuf) concurrent round-trip across 4 threads.
    {
        constexpr size_t kThreads = 4;
        constexpr size_t kIters = 24;
        std::array<std::vector<u8>, kThreads> payloads;
        std::array<std::vector<u8>, kThreads> ref_compressed;
        for (size_t tid = 0; tid < kThreads; ++tid)
        {
            payloads[tid].resize(2048 + tid * 257);
            for (size_t i = 0; i < payloads[tid].size(); ++i)
                payloads[tid][i] = static_cast<u8>(((i / 5) * (tid + 3) + (i % 17) * 11 + tid * 37) & 0xffu);

            u8* ref_buf = nullptr;
            size_t ref_sz = 0;
            _compressLZ(&ref_buf, &ref_sz, payloads[tid].data(), payloads[tid].size());
            CHECK(ref_buf != nullptr && ref_sz > 0);
            if (ref_buf)
            {
                ref_compressed[tid].assign(ref_buf, ref_buf + ref_sz);
                xr_free(ref_buf);
            }
        }

        std::array<size_t, kThreads> ok_counts{};
        std::vector<std::thread> workers;
        workers.reserve(kThreads);
        for (size_t tid = 0; tid < kThreads; ++tid)
        {
            workers.emplace_back(
                [&, tid]()
                {
                    size_t ok = 0;
                    std::vector<u8> local_src = payloads[tid];
                    for (size_t iter = 0; iter < kIters; ++iter)
                    {
                        u8* comp = nullptr;
                        size_t comp_sz = 0;
                        _compressLZ(&comp, &comp_sz, local_src.data(), local_src.size());
                        if (!comp || comp_sz != ref_compressed[tid].size() ||
                            std::memcmp(comp, ref_compressed[tid].data(), comp_sz) != 0)
                        {
                            xr_free(comp);
                            continue;
                        }

                        u8* decomp = nullptr;
                        size_t decomp_sz = 0;
                        const bool dec_ok = _decompressLZ(&decomp, &decomp_sz, comp, comp_sz, local_src.size());
                        if (dec_ok && decomp && decomp_sz == local_src.size() &&
                            std::memcmp(decomp, local_src.data(), local_src.size()) == 0)
                        {
                            ++ok;
                        }
                        xr_free(decomp);
                        xr_free(comp);
                    }
                    ok_counts[tid] = ok;
                });
        }
        for (std::thread& w : workers)
            w.join();
        for (size_t tid = 0; tid < kThreads; ++tid)
            CHECK_EQ(ok_counts[tid], kIters);
    }

    // 3. Immutable trivial_encryptor alternating russian/worldwide keys concurrently across 4 threads.
    {
        constexpr size_t kThreads = 4;
        constexpr size_t kIters = 256;
        constexpr u32 kLen = 512;

        std::array<std::vector<u8>, kThreads> plains;
        std::array<std::vector<u8>, kThreads> ref_ru;
        std::array<std::vector<u8>, kThreads> ref_ww;
        for (size_t tid = 0; tid < kThreads; ++tid)
        {
            plains[tid].resize(kLen);
            for (u32 i = 0; i < kLen; ++i)
                plains[tid][i] = static_cast<u8>((i * 19 + tid * 53 + 7) & 0xffu);
            ref_ru[tid].resize(kLen);
            ref_ww[tid].resize(kLen);
            g_trivial_encryptor.encode(plains[tid].data(), kLen, ref_ru[tid].data(),
                                       trivial_encryptor::key_flag::russian);
            g_trivial_encryptor.encode(plains[tid].data(), kLen, ref_ww[tid].data(),
                                       trivial_encryptor::key_flag::worldwide);
            CHECK(ref_ru[tid] != ref_ww[tid]);
        }

        std::array<size_t, kThreads> ok_counts{};
        std::vector<std::thread> workers;
        workers.reserve(kThreads);
        for (size_t tid = 0; tid < kThreads; ++tid)
        {
            workers.emplace_back(
                [&, tid]()
                {
                    size_t ok = 0;
                    std::vector<u8> enc(kLen);
                    std::vector<u8> dec(kLen);
                    for (size_t iter = 0; iter < kIters; ++iter)
                    {
                        const bool use_ru = ((tid + iter) & 1u) != 0;
                        const auto flag =
                            use_ru ? trivial_encryptor::key_flag::russian : trivial_encryptor::key_flag::worldwide;
                        const auto& expected_enc = use_ru ? ref_ru[tid] : ref_ww[tid];

                        g_trivial_encryptor.encode(plains[tid].data(), kLen, enc.data(), flag);
                        g_trivial_encryptor.decode(enc.data(), kLen, dec.data(), flag);
                        if (enc == expected_enc && dec == plains[tid])
                            ++ok;
                    }
                    ok_counts[tid] = ok;
                });
        }
        for (std::thread& w : workers)
            w.join();
        for (size_t tid = 0; tid < kThreads; ++tid)
            CHECK_EQ(ok_counts[tid], kIters);
    }

    // 4. pauseMngr concurrent register / pause / unregister across 4 threads.
    {
        constexpr size_t kTimerThreads = 3;
        constexpr size_t kIters = 1000;
        std::atomic<bool> stop_pausing{false};

        std::thread pauser(
            [&]()
            {
                bool state = false;
                while (!stop_pausing.load(std::memory_order_acquire))
                {
                    state = !state;
                    g_pauseMngr().Pause(state);
                    (void)g_pauseMngr().Paused();
                    std::this_thread::yield();
                }
            });

        std::vector<std::thread> workers;
        workers.reserve(kTimerThreads);
        for (size_t tid = 0; tid < kTimerThreads; ++tid)
        {
            workers.emplace_back(
                []()
                {
                    for (size_t i = 0; i < kIters; ++i)
                    {
                        CTimer_paused t;
                        if ((i & 31u) == 0)
                            std::this_thread::yield();
                    }
                });
        }
        for (std::thread& w : workers)
            w.join();
        stop_pausing.store(true, std::memory_order_release);
        pauser.join();
        g_pauseMngr().Pause(false);
        CHECK(!g_pauseMngr().Paused());
    }

    // 5. CEventNotifier::ExecuteCallbacks releases m_lock before invoking callbacks (re-entrancy + lock order).
    {
        CEventNotifier<2> notifier;
        std::atomic<int> calls{0};
        std::atomic<int> secondary_calls{0};
        std::mutex external_lock;

        class SecondaryCb final : public CEventNotifierCallbackWithCid
        {
            std::atomic<int>& m_counter;

        public:
            SecondaryCb(CID cid, std::atomic<int>& counter) : CEventNotifierCallbackWithCid(cid), m_counter(counter) {}
            void ProcessEvent() override { m_counter.fetch_add(1, std::memory_order_relaxed); }
        };

        class ReentrantCb final : public CEventNotifierCallbackWithCid
        {
            CEventNotifier<2>& m_notifier;
            std::atomic<int>& m_counter;
            std::atomic<int>& m_secondary_counter;
            std::mutex& m_ext;

        public:
            ReentrantCb(CID cid, CEventNotifier<2>& n, std::atomic<int>& c, std::atomic<int>& sc, std::mutex& ext)
                : CEventNotifierCallbackWithCid(cid), m_notifier(n), m_counter(c), m_secondary_counter(sc), m_ext(ext)
            {
            }
            void ProcessEvent() override
            {
                std::lock_guard<std::mutex> guard(m_ext);
                m_counter.fetch_add(1, std::memory_order_relaxed);
                m_notifier.CreateRegisteredCallback<SecondaryCb>(0, m_secondary_counter);
                m_notifier.UnregisterCallback(GetCid(), 0);
            }
        };

        notifier.CreateRegisteredCallback<ReentrantCb>(0, notifier, calls, secondary_calls, external_lock);
        notifier.FireEvent(0);
        CHECK_EQ(calls.load(), 1);
        CHECK_EQ(secondary_calls.load(), 0);

        notifier.FireEvent(0);
        CHECK_EQ(calls.load(), 1);
        CHECK_EQ(secondary_calls.load(), 1);
    }

    // 6. _ListToSequence concurrent calls across 4 threads.
    {
        constexpr size_t kThreads = 4;
        constexpr size_t kIters = 2048;
        std::array<size_t, kThreads> ok_counts{};
        std::vector<std::thread> workers;
        workers.reserve(kThreads);

        for (size_t tid = 0; tid < kThreads; ++tid)
        {
            workers.emplace_back(
                [&ok_counts, tid]()
                {
                    size_t ok = 0;
                    const xr_string a = ("alpha_" + std::to_string(tid)).c_str();
                    const xr_string b = ("beta_" + std::to_string(tid)).c_str();
                    const xr_string c = ("gamma_" + std::to_string(tid)).c_str();
                    const xr_string expected = a + "," + b + "," + c;
                    const xr_vector<xr_string> vec_str{a, b, c};
                    const xr_vector<shared_str> vec_shared{shared_str(a.c_str()), shared_str(b.c_str()),
                                                           shared_str(c.c_str())};

                    for (size_t i = 0; i < kIters; ++i)
                    {
                        const xr_string seq1 = _ListToSequence(vec_str);
                        const shared_str seq2 = _ListToSequence(vec_shared);
                        if (seq1 == expected && seq2.c_str() && std::string_view(seq2.c_str()) == expected.c_str())
                            ++ok;
                    }
                    ok_counts[tid] = ok;
                });
        }

        for (std::thread& w : workers)
            w.join();
        for (size_t tid = 0; tid < kThreads; ++tid)
            CHECK_EQ(ok_counts[tid], kIters);
    }

    // 4. Lock self-move assignment.
    {
        Lock lock;
        Lock& lock_alias = lock;
        lock = std::move(lock_alias);
        lock.Enter();
        CHECK(lock.IsLocked());
        lock.Leave();
        CHECK(!lock.IsLocked());
    }
}

void test_cooperative_wait_under_pause()
{
    CHECK(TaskScheduler != nullptr);
    if (!TaskScheduler)
        return;

    struct PauseGuard
    {
        ~PauseGuard()
        {
            if (TaskScheduler)
                TaskScheduler->Pause(false);
        }
    } pause_guard;

    // Part A: Nested LIFO cooperative wait while TaskScheduler workers are paused.
    // Reproduces the audio prefill + seqFrameMT deadlock when all workers sleep on shouldPause.
    TaskScheduler->Drain();
    TaskScheduler->Pause(true);
    std::this_thread::sleep_for(std::chrono::milliseconds(10));

    std::mutex cv_mutex;
    std::condition_variable cv;
    std::atomic<bool> in_flight{true};
    std::atomic<int> work_ran{0};

    Task& work_task = TaskManager::AddTask(
        [&]()
        {
            work_ran.fetch_add(1, std::memory_order_relaxed);
            std::lock_guard<std::mutex> lock(cv_mutex);
            in_flight.store(false, std::memory_order_release);
            cv.notify_all();
        });

    Task& outer_task = TaskManager::AddTask(
        [&]()
        {
            while (in_flight.load(std::memory_order_acquire))
            {
                if (TaskScheduler && TaskScheduler->ExecuteOneTask())
                    continue;
                std::unique_lock<std::mutex> lock(cv_mutex);
                if (!in_flight.load(std::memory_order_relaxed))
                    break;
                cv.wait_for(lock, std::chrono::milliseconds(1),
                            [&] { return !in_flight.load(std::memory_order_relaxed); });
            }
        });

    const auto start = std::chrono::steady_clock::now();
    TaskScheduler->Wait(outer_task);
    TaskScheduler->Wait(work_task);
    const auto elapsed_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();

    CHECK(!in_flight.load(std::memory_order_acquire));
    CHECK_EQ(work_ran.load(std::memory_order_acquire), 1);
    CHECK(elapsed_ms < 5000);

    // Part B: Unpaused worker path wakes cooperative waiter via CV notification.
    TaskScheduler->Pause(false);
    in_flight.store(true, std::memory_order_release);

    Task& async_task = TaskManager::AddTask(
        [&]()
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            work_ran.fetch_add(1, std::memory_order_relaxed);
            std::lock_guard<std::mutex> lock(cv_mutex);
            in_flight.store(false, std::memory_order_release);
            cv.notify_all();
        });

    while (in_flight.load(std::memory_order_acquire))
    {
        if (TaskScheduler && TaskScheduler->ExecuteOneTask())
            continue;
        std::unique_lock<std::mutex> lock(cv_mutex);
        if (!in_flight.load(std::memory_order_relaxed))
            break;
        cv.wait_for(lock, std::chrono::milliseconds(1), [&] { return !in_flight.load(std::memory_order_relaxed); });
    }
    TaskScheduler->Wait(async_task);

    CHECK(!in_flight.load(std::memory_order_acquire));
    CHECK_EQ(work_ran.load(std::memory_order_acquire), 2);
}
} // namespace

int main()
{
    Core.Initialize("core_task_manager", "", /*init_fs=*/false);
    test_concurrent_batches_and_children();
    test_chase_lev_lifo_and_fifo_steal();
    test_parallel_for_nested_and_grain1();
    test_stateless_empty_lambda_task();
    test_crandom_determinism_and_concurrency();
    test_shared_str_concurrent_refcount();
    test_shared_str_dock_vs_clean_race();
    test_repeated_shutdown_stress();
    test_resptr_concurrent_copy_and_drop();
    test_smem_dock_vs_clean_race();
    test_intrusive_ptr_self_assign_and_mt();
    test_shared_container_and_motions_mt();
    test_core_cat_a_concurrency_fixes();
    test_cooperative_wait_under_pause();
    Core._destroy();

    return xr_test::finish("core_task_manager");
}
