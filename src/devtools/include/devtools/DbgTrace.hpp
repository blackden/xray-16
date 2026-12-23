#pragma once

// L2 `devtools` (M3.6 #38): `DBG_TRACE` diagnostic trace + Tracy helpers.
//
//   DBG_TRACE("render", "rt %s resized to %ux%u", name, w, h);
//   DBG_ZONE("CEffect_Rain::Born");
//
// A trace line goes to Tracy (`TracyMessage`, when built with XRAY_ENABLE_TRACY) and to the
// installed `TraceRing` sink (the `IDevTools` service installs its own ring while initialised and
// shows it in "Trace Log"). No sink and no Tracy: DBG_TRACE returns before formatting.

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <vector>

#if defined(TRACY_ENABLE)
// Common/Platform.hpp (via xrCore.h) must precede Tracy: on Apple, Tracy pulls <arm/param.h> and
// <mach/boolean.h>, whose ALIGN / TRUE / FALSE Platform.hpp would then redefine (-Werror).
#include "core/xrCore.h"
#include <tracy/Tracy.hpp>
#define DBG_ZONE(name) ZoneScopedN(name)
#else
#define DBG_ZONE(name) ((void)0)
#endif

#define DBG_TRACE(category, ...) ::xray::devtools::Trace(category, __VA_ARGS__)

namespace xray::devtools
{
struct TraceEntry
{
    std::uint64_t sequence = 0; // 1-based, monotonic per ring
    char category[16]{};
    char text[160]{}; // truncated, always NUL-terminated
};

// Fixed ring of the last trace lines; thread-safe.
class TraceRing
{
public:
    static constexpr std::size_t capacity = 256;

    void Push(const char* category, const char* text) noexcept;
    void Clear() noexcept;
    std::uint64_t Total() const noexcept;
    // Oldest -> newest copy of the held entries; returns Total().
    std::uint64_t Snapshot(std::vector<TraceEntry>& out) const;

private:
    mutable std::mutex m_lock;
    std::array<TraceEntry, capacity> m_entries{};
    std::uint64_t m_total = 0;
};

// Process-wide sink hook (like `core::SetPlatformHooks`): nullptr detaches. The previous sink is
// returned so nested owners can restore it.
TraceRing* SetTraceSink(TraceRing* ring) noexcept;
TraceRing* GetTraceSink() noexcept;

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 2, 3)))
#endif
void Trace(const char* category, const char* format, ...) noexcept;
} // namespace xray::devtools
