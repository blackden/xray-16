#include "devtools/DbgTrace.hpp"

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace xray::devtools
{
namespace
{
std::atomic<TraceRing*> g_sink{nullptr};

void copy_truncated(char* dst, std::size_t size, const char* src)
{
    std::snprintf(dst, size, "%s", src ? src : "");
}
} // namespace

void TraceRing::Push(const char* category, const char* text) noexcept
{
    const std::scoped_lock lock(m_lock);
    TraceEntry& e = m_entries[m_total % capacity];
    e.sequence = ++m_total;
    copy_truncated(e.category, sizeof(e.category), category);
    copy_truncated(e.text, sizeof(e.text), text);
}

void TraceRing::Clear() noexcept
{
    const std::scoped_lock lock(m_lock);
    m_total = 0;
}

std::uint64_t TraceRing::Total() const noexcept
{
    const std::scoped_lock lock(m_lock);
    return m_total;
}

std::uint64_t TraceRing::Snapshot(std::vector<TraceEntry>& out) const
{
    const std::scoped_lock lock(m_lock);
    const std::uint64_t count = std::min<std::uint64_t>(m_total, capacity);
    out.clear();
    out.reserve(static_cast<std::size_t>(count));
    for (std::uint64_t seq = m_total - count; seq < m_total; ++seq)
        out.push_back(m_entries[seq % capacity]);
    return m_total;
}

TraceRing* SetTraceSink(TraceRing* ring) noexcept
{
    return g_sink.exchange(ring);
}

TraceRing* GetTraceSink() noexcept
{
    return g_sink.load();
}

void Trace(const char* category, const char* format, ...) noexcept
{
    TraceRing* sink = g_sink.load();
#if !defined(TRACY_ENABLE)
    if (!sink)
        return; // nobody listens: skip the formatting
#endif
    char text[sizeof(TraceEntry::text)] = {};
    if (format)
    {
        va_list args;
        va_start(args, format);
        std::vsnprintf(text, sizeof(text), format, args);
        va_end(args);
    }

#if defined(TRACY_ENABLE)
    char line[sizeof(TraceEntry::category) + sizeof(text) + 4];
    const int length = std::snprintf(line, sizeof(line), "[%s] %s", category ? category : "", text);
    TracyMessage(line, static_cast<std::size_t>(std::clamp(length, 0, static_cast<int>(sizeof(line) - 1))));
#endif
    if (sink)
        sink->Push(category, text);
}
} // namespace xray::devtools
