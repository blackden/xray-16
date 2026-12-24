#include "platform/AlertFormat.hpp"

#include <algorithm>

namespace xray::platform
{
namespace
{
constexpr std::string_view kTruncatedMarker = "\n... (truncated; full trace in log)";

constexpr bool IsUtf8Continuation(char c) noexcept
{
    return (static_cast<unsigned char>(c) & 0xC0u) == 0x80u;
}
} // namespace

std::string TruncateAlertMessage(std::string_view message, std::size_t maxLines, std::size_t maxBytes)
{
    if (message.empty())
        return {};
    if (maxLines == 0 || maxBytes == 0)
        return std::string(kTruncatedMarker);

    const std::size_t limit = std::min(message.size(), maxBytes);
    std::size_t lineCount = 0;
    std::size_t cut = limit;
    bool truncated = message.size() > maxBytes;

    for (std::size_t i = 0; i < limit; ++i)
    {
        if (message[i] == '\n')
        {
            ++lineCount;
            if (lineCount == maxLines && i + 1 < message.size())
            {
                cut = i;
                truncated = true;
                break;
            }
        }
    }

    if (!truncated)
        return std::string(message);

    if (cut < message.size())
    {
        while (cut > 0 && IsUtf8Continuation(message[cut]))
            --cut;
    }

    while (cut > 0 && message[cut - 1] == '\r')
        --cut;

    std::string out;
    out.reserve(cut + kTruncatedMarker.size());
    out.append(message.substr(0, cut));
    out.append(kTruncatedMarker);
    return out;
}
} // namespace xray::platform
