/*
    Copyright (c) 2014-2021 OpenXRay

    Licensed under the Apache License, Version 2.0 (the "License");
    you may not use this file except in compliance with the License.
    You may obtain a copy of the License at

        http://www.apache.org/licenses/LICENSE-2.0

    Unless required by applicable law or agreed to in writing, software
    distributed under the License is distributed on an "AS IS" BASIS,
    WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
    See the License for the specific language governing permissions and
    limitations under the License.
*/
#include "stdafx.h"

#include "core/Threading/Task.hpp"
#include "core/Threading/TaskManager.hpp"

#include "core/PlatformHooks.h"

#include "math/fast_lc16.hpp"

#include <algorithm>
#include <thread>

#if defined(XR_ARCHITECTURE_X64)
#include <immintrin.h>
#elif defined(XR_ARCHITECTURE_ARM64)
#include "sse2neon.h"
#else
#error Add your platform here
#endif

xr_unique_ptr<TaskManager> TaskScheduler;

static constexpr size_t OTHER_THREADS_COUNT = 1; // Primary and Secondary thread

class TaskStorageSize
{
    template <int E, typename Dummy = void> // XXX: remove Dummy workaround when gcc will finally match the standard
    struct PowerOfTwo
    {
        static constexpr size_t value = 2 * PowerOfTwo<E - 1>::value;
    };

    template <typename Dummy> struct PowerOfTwo<0, Dummy>
    {
        static constexpr size_t value = 1;
    };

public:
    template <size_t Power> static constexpr size_t Get() { return PowerOfTwo<Power>::value; }
};

static constexpr size_t TASK_STORAGE_SIZE = TaskStorageSize::Get<12>(); // 4096 tasks
static constexpr size_t TASK_STORAGE_MASK = TASK_STORAGE_SIZE - 1;

class TaskAllocator
{
    size_t m_allocated{};
    Task m_storage[TASK_STORAGE_SIZE];

public:
    Task* allocate() noexcept
    {
        Task* task = &m_storage[m_allocated++ & TASK_STORAGE_MASK];
        VERIFY(task->IsFinished());
        return task;
    }
} static thread_local s_tl_allocator;

// Single-owner (push_bottom/pop_bottom), multi-thief (steal_top) Chase-Lev
// circular work-stealing deque. Synchronization edges sit directly on atomic
// operations (no standalone atomic_thread_fence) for clean TSan / ARM64 behavior.
class TaskQueue
{
    alignas(64) std::atomic<int64_t> m_top{0};
    alignas(64) std::atomic<int64_t> m_bottom{0};
    std::atomic<Task*> m_buffer[TASK_STORAGE_SIZE]{};

public:
    void reset() noexcept
    {
        m_top.store(0, std::memory_order_relaxed);
        m_bottom.store(0, std::memory_order_relaxed);
    }

    void push_bottom(Task* task) noexcept
    {
        const int64_t b = m_bottom.load(std::memory_order_relaxed);
        [[maybe_unused]] const int64_t t = m_top.load(std::memory_order_acquire);
        VERIFY2(b - t < static_cast<int64_t>(TASK_STORAGE_SIZE), "Task queue overflow");
        m_buffer[static_cast<size_t>(b) & TASK_STORAGE_MASK].store(task, std::memory_order_release);
        m_bottom.store(b + 1, std::memory_order_seq_cst);
    }

    Task* pop_bottom() noexcept
    {
        const int64_t b = m_bottom.load(std::memory_order_relaxed) - 1;
        m_bottom.store(b, std::memory_order_seq_cst);
        int64_t t = m_top.load(std::memory_order_seq_cst);

        if (t <= b)
        {
            Task* task = m_buffer[static_cast<size_t>(b) & TASK_STORAGE_MASK].load(std::memory_order_acquire);
            if (t == b)
            {
                if (!m_top.compare_exchange_strong(t, t + 1, std::memory_order_seq_cst, std::memory_order_relaxed))
                    task = nullptr;
                m_bottom.store(b + 1, std::memory_order_seq_cst);
            }
            return task;
        }
        else
        {
            m_bottom.store(b + 1, std::memory_order_seq_cst);
            return nullptr;
        }
    }

    Task* steal_top() noexcept
    {
        int64_t t = m_top.load(std::memory_order_seq_cst);
        const int64_t b = m_bottom.load(std::memory_order_seq_cst);
        if (t >= b)
            return nullptr;

        Task* task = m_buffer[static_cast<size_t>(t) & TASK_STORAGE_MASK].load(std::memory_order_acquire);
        if (!m_top.compare_exchange_strong(t, t + 1, std::memory_order_seq_cst, std::memory_order_relaxed))
            return nullptr;
        return task;
    }

    size_t size() const noexcept
    {
        const int64_t b = m_bottom.load(std::memory_order_acquire);
        const int64_t t = m_top.load(std::memory_order_acquire);
        return b > t ? static_cast<size_t>(b - t) : 0;
    }

    bool empty() const noexcept { return size() == 0; }
};

struct TaskWorkerStats
{
    std::atomic_size_t allocatedTasks{};
    std::atomic_size_t pushedTasks{};
    std::atomic_size_t finishedTasks{};
};

class TaskWorker : public TaskQueue, public TaskWorkerStats
{
public:
    fast_lc16 random{this};
    size_t id{size_t(-1)};
} static thread_local s_tl_worker;

TaskManager::TaskManager()
{
    ZoneScoped;
    const size_t max_workers = std::clamp<size_t>(std::thread::hardware_concurrency(), 2, MAX_WORKERS);
    workers.reserve(max_workers);
    RegisterThisThreadAsWorker();
    s_active_manager.store(this, std::memory_order_release);
}

void TaskManager::SpawnThreads()
{
    ZoneScoped;

    const size_t max_workers = std::clamp<size_t>(std::thread::hardware_concurrency(), 2, MAX_WORKERS);
    const size_t threads = max_workers - OTHER_THREADS_COUNT;
    workerThreads.reserve(threads);

    {
        std::lock_guard lock{m_startup_mutex};
        m_registered_workers = 0;
    }

    for (size_t i = 0; i < threads; ++i)
    {
        workerThreads.emplace_back(Threading::RunThread("Task Worker", &TaskManager::TaskWorkerStart, this));
    }

    std::unique_lock lock{m_startup_mutex};
    m_startup_cv.wait(lock, [this, threads]() { return m_registered_workers >= threads; });
}

void TaskManager::WakeOne() noexcept
{
    m_work_epoch.fetch_add(1, std::memory_order_seq_cst);
    if (m_sleeping_workers.load(std::memory_order_seq_cst) > 0)
    {
        std::lock_guard lock{m_wake_mutex};
        m_wake_cv.notify_one();
    }
}

void TaskManager::WakeAll() noexcept
{
    m_work_epoch.fetch_add(1, std::memory_order_seq_cst);
    if (m_sleeping_workers.load(std::memory_order_seq_cst) > 0)
    {
        std::lock_guard lock{m_wake_mutex};
        m_wake_cv.notify_all();
    }
}

void TaskManager::Drain()
{
    ZoneScoped;
    if (m_shutdown_done.load(std::memory_order_acquire) || shouldStop.load(std::memory_order_acquire))
        return;

    for (;;)
    {
        while (ExecuteOneTask())
        {
        }

        bool any_non_empty = false;
        {
            std::shared_lock guard{workersLock};
            for (const TaskWorker* worker : workers)
            {
                if (worker && !worker->empty())
                {
                    any_non_empty = true;
                    break;
                }
            }
        }

        if (any_non_empty)
        {
            WakeAll();
            std::this_thread::yield();
            continue;
        }

        if (activeWorkersCount.load(std::memory_order_acquire) == 0)
            break;

        std::this_thread::yield();
    }
}

void TaskManager::Shutdown()
{
    ZoneScoped;
    if (m_shutdown_done.exchange(true, std::memory_order_acq_rel))
        return;

    shouldPause.store(false, std::memory_order_release);

    // Drain outstanding tasks while worker threads and their TLS allocators are still alive.
    for (;;)
    {
        while (ExecuteOneTask())
        {
        }

        bool any_non_empty = false;
        {
            std::shared_lock guard{workersLock};
            for (const TaskWorker* worker : workers)
            {
                if (worker && !worker->empty())
                {
                    any_non_empty = true;
                    break;
                }
            }
        }

        if (any_non_empty)
        {
            WakeAll();
            std::this_thread::yield();
            continue;
        }

        if (activeWorkersCount.load(std::memory_order_acquire) == 0)
            break;

        std::this_thread::yield();
    }

    {
        std::unique_lock guard{workersLock};
        for (size_t i = 0; i < MAX_WORKERS; ++i)
            m_published_workers[i].store(nullptr, std::memory_order_release);
        m_published_count.store(0, std::memory_order_release);
    }

    shouldStop.store(true, std::memory_order_release);
    WakeAll();

    while (Task* t = s_tl_worker.pop_bottom())
    {
        ExecuteTask(*t);
    }

    for (auto& thread : workerThreads)
    {
        if (thread.joinable())
            thread.join();
    }
    workerThreads.clear();

    while (Task* t = s_tl_worker.pop_bottom())
    {
        ExecuteTask(*t);
    }

    TaskManager* expected = this;
    s_active_manager.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);

    UnregisterThisThreadAsWorker();
}

TaskManager::~TaskManager()
{
    Shutdown();
}

void TaskManager::RegisterThisThreadAsWorker()
{
    ZoneScoped;
    std::unique_lock guard{workersLock};

    const size_t max_workers = std::clamp<size_t>(std::thread::hardware_concurrency(), 2, MAX_WORKERS);
    R_ASSERT2(workers.size() < max_workers,
              "You must change OTHER_THREADS_COUNT if you want to register more custom threads.");

    if (s_tl_worker.empty())
        s_tl_worker.reset();

    const size_t idx = workers.size();
    s_tl_worker.id = idx;
    workers.emplace_back(&s_tl_worker);
    m_published_workers[idx].store(&s_tl_worker, std::memory_order_release);
    m_published_count.store(idx + 1, std::memory_order_release);
}

void TaskManager::UnregisterThisThreadAsWorker()
{
    ZoneScoped;
    const bool stopping = shouldStop.load(std::memory_order_acquire);
    // Wait for active workers outside workersLock so readers cannot race with
    // thread-local TaskWorker teardown.
    if (!stopping)
        shouldPause.store(true, std::memory_order_release);
    while (activeWorkersCount.load(std::memory_order_acquire) != 0)
        Sleep(1);

    {
        std::unique_lock guard{workersLock};
        const auto it = std::find(workers.begin(), workers.end(), &s_tl_worker);
        if (it != workers.end())
            workers.erase(it);

        if (!stopping)
        {
            for (size_t i = 0; i < MAX_WORKERS; ++i)
                m_published_workers[i].store(i < workers.size() ? workers[i] : nullptr, std::memory_order_release);
            m_published_count.store(workers.size(), std::memory_order_release);
        }
        s_tl_worker.id = size_t(-1);
    }

    if (!stopping)
    {
        shouldPause.store(false, std::memory_order_release);
        WakeAllWorkers();
    }
}

void TaskManager::SetThreadStatus(bool active) noexcept
{
    if (active)
        activeWorkersCount.fetch_add(1, std::memory_order_acq_rel);
    else
        activeWorkersCount.fetch_sub(1, std::memory_order_acq_rel);
}

void TaskManager::TaskWorkerStart()
{
    RegisterThisThreadAsWorker();
    SetThreadStatus(true);

    {
        std::lock_guard lock{m_startup_mutex};
        ++m_registered_workers;
    }
    m_startup_cv.notify_all();

    while (!shouldStop.load(std::memory_order_acquire))
    {
        if (!shouldPause.load(std::memory_order_acquire))
        {
            if (ExecuteOneTask())
                continue;
        }

        const u64 epoch = m_work_epoch.load(std::memory_order_seq_cst);

        // Final check after capturing epoch to avoid sleeping past newly pushed work.
        if (!shouldStop.load(std::memory_order_acquire) && !shouldPause.load(std::memory_order_acquire) &&
            ExecuteOneTask())
        {
            continue;
        }

        SetThreadStatus(false);
        {
            std::unique_lock lock{m_wake_mutex};
            m_sleeping_workers.fetch_add(1, std::memory_order_seq_cst);
            m_wake_cv.wait(lock,
                           [this, epoch]()
                           {
                               const u64 cur_epoch = m_work_epoch.load(std::memory_order_seq_cst);
                               return shouldStop.load(std::memory_order_acquire) ||
                                      (cur_epoch != epoch && !shouldPause.load(std::memory_order_acquire));
                           });
            m_sleeping_workers.fetch_sub(1, std::memory_order_seq_cst);
        }
        SetThreadStatus(true);
    }

    // Finish all pending tasks on this worker while still counted active.
    while (Task* t = s_tl_worker.pop_bottom())
    {
        ExecuteTask(*t);
    }

    SetThreadStatus(false);

    // Prepare to exit.
    UnregisterThisThreadAsWorker();
}

// Lock-free thief scan over published worker snapshot table.
Task* TaskManager::TryToSteal() const
{
    const size_t count = m_published_count.load(std::memory_order_acquire);
    if (count <= 1)
        return nullptr;

    const size_t start = static_cast<size_t>(s_tl_worker.random()) % count;
    for (size_t step = 0; step < count; ++step)
    {
        const size_t idx = (start + step) % count;
        TaskWorker* other = m_published_workers[idx].load(std::memory_order_acquire);
        if (!other || other == &s_tl_worker)
            continue;
        if (Task* task = other->steal_top())
        {
            if (!other->empty())
            {
                if (auto* mgr = s_active_manager.load(std::memory_order_acquire))
                    mgr->WakeOne();
            }
            return task;
        }
    }
    return nullptr;
}

Task* TaskManager::AllocateTask() noexcept
{
    s_tl_worker.allocatedTasks.fetch_add(1, std::memory_order_relaxed);
    return s_tl_allocator.allocate();
}

void TaskManager::PushTask(Task& task) noexcept
{
    s_tl_worker.push_bottom(&task);
    if (auto* mgr = s_active_manager.load(std::memory_order_acquire))
        mgr->WakeOne();
    s_tl_worker.pushedTasks.fetch_add(1, std::memory_order_relaxed);
}

void TaskManager::WakeAllWorkers() noexcept
{
    if (auto* mgr = s_active_manager.load(std::memory_order_acquire))
        mgr->WakeAll();
}

void TaskManager::ExecuteTask(Task& task)
{
    task();
    s_tl_worker.finishedTasks.fetch_add(1, std::memory_order_relaxed);
}

void TaskManager::RunTask(Task& task)
{
    ExecuteTask(task);
}

void TaskManager::Wait(const Task& task, bool updateSystemEvents /*= false*/) const
{
    ZoneScoped;
    while (!task.IsFinished())
    {
        ExecuteOneTask();
        if (s_tl_worker.id == 0 && (xrDebug::ProcessingFailure() || updateSystemEvents))
        {
            // Necessary to prevent dead locks; filled by L1 `platform` (no-op headless).
            if (const auto pump = core::GetPlatformHooks().pump_events)
                pump();
        }
    }
}

bool TaskManager::ExecuteOneTask() const
{
    Task* task = s_tl_worker.pop_bottom();

    if (!task)
        task = TryToSteal();

    if (task)
    {
        ExecuteTask(*task);
        return true;
    }
    return false;
}

size_t TaskManager::GetWorkersCount() const noexcept
{
    return m_published_count.load(std::memory_order_acquire);
}

size_t TaskManager::GetCurrentWorkerID() noexcept
{
    return s_tl_worker.id;
}

void TaskManager::GetStats(size_t& allocated, size_t& pushed, size_t& finished)
{
    std::shared_lock guard{workersLock};
    for (const TaskWorker* worker : workers)
    {
        allocated += worker->allocatedTasks.load(std::memory_order_relaxed);
        pushed += worker->pushedTasks.load(std::memory_order_relaxed);
        finished += worker->finishedTasks.load(std::memory_order_relaxed);
    }
}
