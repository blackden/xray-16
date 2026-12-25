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

#include "core/Threading/ScopeLock.hpp"

#include "core/PlatformHooks.h"

#include <thread>

#include "math/fast_lc16.hpp"

#include <random>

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

// Multi producer
// Multi consumer
class TaskQueue
{
    std::atomic_size_t m_head_pos{};
    std::atomic_size_t m_tail_pos{};
    std::atomic<Task*> m_storage[TASK_STORAGE_SIZE]{};

public:
    void push(Task* task) noexcept
    {
        const auto task_pos = m_tail_pos.fetch_add(1, std::memory_order_acq_rel);
        VERIFY2(task_pos - m_head_pos.load(std::memory_order_acquire) < TASK_STORAGE_SIZE, "Task queue overflow");
        m_storage[task_pos & TASK_STORAGE_MASK].store(task, std::memory_order_release);
    }

    Task* pop() noexcept
    {
        size_t head_pos = m_head_pos.load(std::memory_order_acquire);
        Task* task = m_storage[head_pos & TASK_STORAGE_MASK].load(std::memory_order_acquire);
        if (!task)
            return nullptr;

        const bool success = m_head_pos.compare_exchange_weak(head_pos, head_pos + 1, std::memory_order_acq_rel);
        if (success)
        {
            m_storage[head_pos & TASK_STORAGE_MASK].store(nullptr, std::memory_order_release);
            return task;
        }
        return nullptr;
    }

    Task* steal() noexcept { return pop(); }

    size_t size() const noexcept
    {
        const size_t tail = m_tail_pos.load(std::memory_order_acquire);
        const size_t head = m_head_pos.load(std::memory_order_acquire);
        return tail >= head ? tail - head : 0;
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
    workers.reserve(std::thread::hardware_concurrency());
    RegisterThisThreadAsWorker();
}

void TaskManager::SpawnThreads()
{
    ZoneScoped;

    const u32 threads = workers.capacity() - OTHER_THREADS_COUNT;
    workerThreads.reserve(threads);

    for (u32 i = 0; i < threads; ++i)
    {
        workerThreads.emplace_back(Threading::RunThread("Task Worker", &TaskManager::TaskWorkerStart, this));
    }
}

TaskManager::~TaskManager()
{
    ZoneScoped;
    shouldStop.store(true, std::memory_order_release);

    // Event::Set() wakes up only one thread
    // Try to wake all of them
    const auto count = workerThreads.size();
    for (size_t i = 0; i < count; ++i)
        newWorkArrived.Set();

    // Finish all pending tasks
    while (Task* t = s_tl_worker.pop())
    {
        ExecuteTask(*t);
    }

    UnregisterThisThreadAsWorker();
    for (;;)
    {
        {
            std::shared_lock guard{workersLock};
            if (workers.empty())
                break;
        }
        newWorkArrived.Set();
        Sleep(0);
    }
    for (auto& thread : workerThreads)
    {
        if (thread.joinable())
            thread.join();
    }
}

void TaskManager::RegisterThisThreadAsWorker()
{
    ZoneScoped;
    std::unique_lock guard{workersLock};

    R_ASSERT2(workers.size() < std::thread::hardware_concurrency(),
              "You must change OTHER_THREADS_COUNT if you want to register more custom threads.");

    s_tl_worker.id = workers.size();
    workers.emplace_back(&s_tl_worker);
}

void TaskManager::UnregisterThisThreadAsWorker()
{
    ZoneScoped;
    // Wait for active workers outside workersLock so ExecuteOneTask() taking
    // shared_lock cannot deadlock against us.
    shouldPause.store(true, std::memory_order_release);
    while (activeWorkersCount.load(std::memory_order_acquire))
        Sleep(2);

    {
        std::unique_lock guard{workersLock};
        s_tl_worker.id = size_t(-1);

        const auto it = std::find(workers.begin(), workers.end(), &s_tl_worker);
        if (it != workers.end())
            workers.erase(it);
    }

    shouldPause.store(false, std::memory_order_release);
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

    while (!shouldStop.load(std::memory_order_acquire))
    {
        if (!shouldPause.load(std::memory_order_acquire))
        {
            if (ExecuteOneTask())
                continue;
        }

        SetThreadStatus(false);
        {
            do
            {
                newWorkArrived.Wait();
            } while (shouldPause.load(std::memory_order_acquire) && !shouldStop.load(std::memory_order_acquire));
        }
        SetThreadStatus(true);
    }

    SetThreadStatus(false);

    // Finish all pending tasks
    while (Task* t = s_tl_worker.pop())
    {
        ExecuteTask(*t);
    }

    // Prepare to exit
    UnregisterThisThreadAsWorker();
}

// Caller must hold workersLock (shared or unique).
Task* TaskManager::TryToSteal() const
{
    if (workers.size() <= 1)
        return nullptr;

    std::uniform_int_distribution<u16> dist{0, static_cast<u16>(workers.size() - 1)};

    int steal_attempts = 5;
    int max_iters = 16;
    while (steal_attempts > 0 && max_iters > 0)
    {
        --max_iters;
        const auto idx = dist(s_tl_worker.random);
        TaskWorker* other = workers[idx];
        if (other == &s_tl_worker)
            continue;
        if (auto* task = other->steal())
        {
            if (!other->empty())
                newWorkArrived.Set();
            return task;
        }
        --steal_attempts;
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
    s_tl_worker.push(&task);
    newWorkArrived.Set();
    s_tl_worker.pushedTasks.fetch_add(1, std::memory_order_relaxed);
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
    Task* task = s_tl_worker.pop();

    if (!task)
    {
        std::shared_lock guard{workersLock};
        if (!workers.empty())
            task = workers[0]->steal();

        if (!task)
            task = TryToSteal();
    }

    if (task)
    {
        ExecuteTask(*task);
        return true;
    }
    return false;
}

size_t TaskManager::GetWorkersCount() const noexcept
{
    std::shared_lock guard{workersLock};
    return workers.size();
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
