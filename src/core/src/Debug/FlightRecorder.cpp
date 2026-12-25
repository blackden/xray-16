#include "stdafx.h"
#pragma hdrstop

#include "core/Debug/FlightRecorder.h"

#include <chrono>
#include <functional>
#include <thread>

namespace xray::core
{
namespace
{
constexpr size_t kFlightSlots = 64;
constexpr size_t kSlotMask = kFlightSlots - 1;

FlightSlot g_slots[kFlightSlots]{};
std::atomic<u64> g_write_seq{0};
std::atomic<u64> g_base_us{0};

pcstr KindToString(FlightEventKind kind) noexcept
{
    switch (kind)
    {
    case FlightEventKind::EngineInit:
        return "EngineInit";
    case FlightEventKind::LevelLoad:
        return "LevelLoad";
    case FlightEventKind::AssetOpen:
        return "AssetOpen";
    case FlightEventKind::LuaCall:
        return "LuaCall";
    case FlightEventKind::EventBus:
        return "EventBus";
    case FlightEventKind::NetSave:
        return "NetSave";
    case FlightEventKind::Shutdown:
        return "Shutdown";
    }
    return "Unknown";
}

struct SnapshotEntry
{
    u64 seq;
    u64 timestamp_us;
    u32 thread_hash;
    FlightEventKind kind;
    char detail[72];
};

struct BufferWriter
{
    char* out;
    size_t limit;
    size_t pos;

    void put_char(char c) noexcept
    {
        if (pos < limit)
            out[pos++] = c;
    }

    void put_str(pcstr s) noexcept
    {
        if (!s)
            return;
        while (*s != '\0' && pos < limit)
            out[pos++] = *s++;
    }

    void put_u64(u64 val) noexcept
    {
        char tmp[24];
        size_t n = 0;
        do
        {
            tmp[n++] = static_cast<char>('0' + (val % 10));
            val /= 10;
        } while (val != 0);

        while (n > 0 && pos < limit)
            out[pos++] = tmp[--n];
    }

    void put_hex32(u32 val) noexcept
    {
        static constexpr char kHex[] = "0123456789abcdef";
        for (int shift = 28; shift >= 0 && pos < limit; shift -= 4)
            out[pos++] = kHex[(val >> shift) & 0xFU];
    }
};
} // namespace

void RecordFlightEvent(FlightEventKind kind, pcstr detail) noexcept
{
    const u64 idx = g_write_seq.fetch_add(1, std::memory_order_relaxed);
    FlightSlot& slot = g_slots[idx & kSlotMask];

    const u64 event_seq = idx + 1;
    const u64 committed_seq = event_seq * 2;
    const u64 in_progress_seq = committed_seq - 1;

    // Synchronize with any prior writer to this slot before mutating non-atomic payload fields.
    u64 prev = slot.seq.load(std::memory_order_acquire);
    for (int spin = 0; (prev & 1ULL) != 0 && spin < 1024; ++spin)
        prev = slot.seq.load(std::memory_order_acquire);

    slot.seq.store(in_progress_seq, std::memory_order_release);

    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    const u64 now_us = static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(now).count());
    u64 base = g_base_us.load(std::memory_order_relaxed);
    if (base == 0)
    {
        u64 expected = 0;
        const u64 candidate = (now_us == 0) ? 1 : now_us;
        if (g_base_us.compare_exchange_strong(expected, candidate, std::memory_order_relaxed))
            base = candidate;
        else
            base = expected;
    }
    slot.timestamp_us = (now_us >= base) ? (now_us - base) : 0;

    const size_t tid_hash = std::hash<std::thread::id>{}(std::this_thread::get_id());
    if constexpr (sizeof(size_t) > sizeof(u32))
        slot.thread_hash = static_cast<u32>(tid_hash ^ (tid_hash >> 32));
    else
        slot.thread_hash = static_cast<u32>(tid_hash);

    slot.kind = kind;
    slot.reserved[0] = 0;
    slot.reserved[1] = 0;
    slot.reserved[2] = 0;

    if (detail)
    {
        size_t i = 0;
        for (; i < sizeof(slot.detail) - 1 && detail[i] != '\0'; ++i)
        {
            const char ch = detail[i];
            slot.detail[i] = (ch == '\n' || ch == '\r') ? ' ' : ch;
        }
        slot.detail[i] = '\0';
    }
    else
    {
        slot.detail[0] = '\0';
    }

    slot.seq.store(committed_seq, std::memory_order_release);
}

size_t DumpFlightRecorder(char* out, size_t capacity) noexcept
{
    if (!out || capacity == 0)
        return 0;

    out[0] = '\0';

    SnapshotEntry entries[kFlightSlots]{};
    size_t count = 0;

    for (size_t i = 0; i < kFlightSlots; ++i)
    {
        const u64 s1 = g_slots[i].seq.load(std::memory_order_acquire);
        if (s1 == 0 || (s1 & 1ULL) != 0)
            continue;

        SnapshotEntry entry{};
        entry.seq = s1 >> 1;
        entry.timestamp_us = g_slots[i].timestamp_us;
        entry.thread_hash = g_slots[i].thread_hash;
        entry.kind = g_slots[i].kind;
        for (size_t j = 0; j < sizeof(entry.detail); ++j)
        {
            const char c = g_slots[i].detail[j];
            entry.detail[j] = c;
            if (c == '\0')
                break;
        }
        entry.detail[sizeof(entry.detail) - 1] = '\0';

        std::atomic_thread_fence(std::memory_order_acquire);
        const u64 s2 = g_slots[i].seq.load(std::memory_order_acquire);
        if (s1 != s2)
            continue;

        entries[count++] = entry;
    }

    // Insertion sort chronologically (oldest -> newest) without <algorithm> or heap.
    for (size_t i = 1; i < count; ++i)
    {
        const SnapshotEntry key = entries[i];
        size_t j = i;
        while (j > 0 && entries[j - 1].seq > key.seq)
        {
            entries[j] = entries[j - 1];
            --j;
        }
        entries[j] = key;
    }

    BufferWriter writer{out, capacity - 1, 0};
    for (size_t i = 0; i < count && writer.pos < writer.limit; ++i)
    {
        const SnapshotEntry& e = entries[i];
        writer.put_str("[#");
        writer.put_u64(e.seq);
        writer.put_str(" +");
        writer.put_u64(e.timestamp_us / 1000);
        writer.put_str("ms tid=");
        writer.put_hex32(e.thread_hash);
        writer.put_char(' ');
        writer.put_str(KindToString(e.kind));
        writer.put_str("] ");
        writer.put_str(e.detail);
        writer.put_char('\n');
    }

    out[writer.pos] = '\0';
    return writer.pos;
}

void ResetFlightRecorderForTests() noexcept
{
    g_write_seq.store(0, std::memory_order_relaxed);
    g_base_us.store(0, std::memory_order_relaxed);
    for (size_t i = 0; i < kFlightSlots; ++i)
    {
        g_slots[i].seq.store(0, std::memory_order_release);
        g_slots[i].timestamp_us = 0;
        g_slots[i].thread_hash = 0;
        g_slots[i].kind = FlightEventKind::EngineInit;
        g_slots[i].reserved[0] = 0;
        g_slots[i].reserved[1] = 0;
        g_slots[i].reserved[2] = 0;
        g_slots[i].detail[0] = '\0';
    }
}
} // namespace xray::core
