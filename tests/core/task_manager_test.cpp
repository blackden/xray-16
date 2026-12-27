#include "common/xr_test.hpp"

#include "core/xrCore.h"
#include "core/Threading/ParallelFor.hpp"
#include "core/Threading/TaskManager.hpp"
#include "math/_random.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <string_view>
#include <thread>
#include <type_traits>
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
    Core._destroy();

    return xr_test::finish("core_task_manager");
}
