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
#pragma once

#include "core/Threading/Task.hpp"

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <shared_mutex>

class TaskWorker;

class TaskManager final
{
private:
    static constexpr size_t MAX_WORKERS = 64;

    xr_vector<TaskWorker*> workers;
    xr_vector<std::thread> workerThreads;
    mutable std::shared_mutex workersLock;

    // Lock-free snapshot table for thief reads (never takes workersLock in TryToSteal).
    std::atomic<TaskWorker*> m_published_workers[MAX_WORKERS]{};
    std::atomic_size_t m_published_count{0};
    inline static std::atomic<TaskManager*> s_active_manager{nullptr};

    // Epoch + CV batch wake mechanism (replaces single-wake Event).
    std::mutex m_wake_mutex;
    std::condition_variable m_wake_cv;
    std::atomic<u32> m_sleeping_workers{0};
    std::atomic<u64> m_work_epoch{0};

    // Startup barrier ensuring spawned workers are registered before SpawnThreads() returns.
    std::mutex m_startup_mutex;
    std::condition_variable m_startup_cv;
    size_t m_registered_workers{0};

    std::atomic_size_t activeWorkersCount{};

    std::atomic_bool shouldPause{};
    std::atomic_bool shouldStop{};
    std::atomic_bool m_shutdown_done{false};

private:
    ICN void TaskWorkerStart();

    [[nodiscard]] Task* TryToSteal() const;

    [[nodiscard]] static Task* AllocateTask() noexcept;

    static void ExecuteTask(Task& task);

    void SetThreadStatus(bool active) noexcept;

    void WakeOne() noexcept;
    void WakeAll() noexcept;
    void DrainPendingTasks();

public:
    TaskManager();
    ~TaskManager();

    void SpawnThreads();
    void Drain();
    void Shutdown();

    void RegisterThisThreadAsWorker();
    void UnregisterThisThreadAsWorker();

public:
    // Create a task, but don't run it yet
    template <typename Invokable> [[nodiscard]] static Task& CreateTask(Invokable func)
    {
        return *new (AllocateTask()) Task(func);
    }

    // Create a task as child, but don't run it yet
    template <typename Invokable> [[nodiscard]] static Task& CreateTask(Task& parent, Invokable func)
    {
        return *new (AllocateTask()) Task(func, &parent);
    }

    // Run task in parallel
    static void PushTask(Task& task) noexcept;

    // Wake all sleeping workers (used for batch work submission such as ParallelFor::Run)
    static void WakeAllWorkers() noexcept;

    // Run task immediately in this thread
    static void RunTask(Task& task);

    // Shortcut: create a task and run it immediately
    template <typename Invokable> static Task& AddTask(Invokable func)
    {
        Task& task = CreateTask(func);
        PushTask(task);
        return task;
    }

    // Shortcut: create task and run it immediately
    template <typename Invokable> static Task& AddTask(Task& parent, Invokable func)
    {
        Task& task = CreateTask(parent, func);
        PushTask(task);
        return task;
    }

public:
    void Wait(const Task& task, bool updateSystemEvents = false) const;
    bool ExecuteOneTask() const;

    void Pause(bool pause)
    {
        shouldPause.store(pause, std::memory_order_release);
        if (!pause)
            WakeAllWorkers();
    }

public:
    [[nodiscard]] size_t GetWorkersCount() const noexcept;
    [[nodiscard]] static size_t GetCurrentWorkerID() noexcept;
    void GetStats(size_t& allocated, size_t& pushed, size_t& finished);
};

extern xr_unique_ptr<TaskManager> TaskScheduler;
