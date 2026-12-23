#pragma once

// L1 `platform`: pure keyboard-text and wheel helpers (M2.5 #27). No SDL types,
// no state beyond ScrollAccumulator: unit-tested in `tests/platform/`.

#include <cstdint>
#include <string>
#include <string_view>

namespace xray::platform
{
// Collects fractional wheel deltas (trackpads send 0.1 .. 0.5 per event) and
// hands out whole steps; the remainder carries to the next Push(). A step in
// the opposite direction drops the remainder, so reversing never lags.
class ScrollAccumulator
{
public:
    struct Steps
    {
        int x{};
        int y{};
    };

    Steps Push(float dx, float dy) noexcept;
    void Reset() noexcept { m_rest_x = m_rest_y = 0.0f; }

    float RestX() const noexcept { return m_rest_x; }
    float RestY() const noexcept { return m_rest_y; }

private:
    float m_rest_x{};
    float m_rest_y{};
};

// Drops ASCII control bytes (0x00..0x1F, 0x7F) from text-input UTF-8: Backspace,
// Enter, Escape and Delete are keys, never text, even if an OS/IME emits them.
// Multi-byte sequences are untouched (their bytes are all >= 0x80).
std::string SanitizeTextInput(std::string_view utf8);

// UTF-8 -> Windows-1251 (the encoding of game text and fonts), independent of
// the process locale: macOS/Linux UTF-8 locales cannot narrow Cyrillic to one
// byte. ASCII passes through; code points without a CP1251 byte and malformed
// sequences become `fallback`.
std::string Utf8ToCp1251(std::string_view utf8, char fallback = '?');

// A text event queued before the last text-input start/stop (both SDL tick
// nanoseconds) belongs to the previous input target: drop it. 0 = never changed.
constexpr bool IsStaleTextEvent(std::uint64_t event_ns, std::uint64_t changed_ns) noexcept
{
    return changed_ns != 0 && event_ns <= changed_ns;
}
} // namespace xray::platform
