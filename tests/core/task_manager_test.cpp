#include "common/xr_test.hpp"

#include "core/Threading/TaskManager.hpp"
#include "core/xrCore.h"

#include <cstddef>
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
} // namespace

int main()
{
    Core.Initialize("core_task_manager", "", /*init_fs=*/false);
    test_concurrent_batches_and_children();
    Core._destroy();

    return xr_test::finish("core_task_manager");
}
