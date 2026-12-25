#pragma once

#include "Common/Platform.hpp"
#include "core/xr_types.h"

#include <atomic>
#include <cstddef>

namespace xray::core
{
enum class FlightEventKind : u8
{
    EngineInit = 0,
    LevelLoad,
    AssetOpen,
    LuaCall,
    EventBus,
    NetSave,
    Shutdown,
};

struct alignas(32) FlightSlot
{
    std::atomic<u64> seq;
    u64 timestamp_us;
    u32 thread_hash;
    FlightEventKind kind;
    u8 reserved[3];
    char detail[72];
};
static_assert(sizeof(FlightSlot) == 96);
static_assert(std::atomic<u64>::is_always_lock_free);

void RecordFlightEvent(FlightEventKind kind, pcstr detail) noexcept;
size_t DumpFlightRecorder(char* out, size_t capacity) noexcept;
void ResetFlightRecorderForTests() noexcept;
} // namespace xray::core
