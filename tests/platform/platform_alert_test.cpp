// CTest `platform_alert` (M4.2 #51): pure alert-message truncation helper from
// `platform/AlertFormat.hpp` — line limit, byte limit, CRLF trimming, UTF-8
// multi-byte boundary safety, and zero-limit guards.

#include "common/xr_test.hpp"

#include "platform/AlertFormat.hpp"

#include <cstddef>
#include <string>
#include <string_view>

using namespace xray::platform;

namespace
{
constexpr std::string_view kMarker = "\n... (truncated; full trace in log)";

bool IsValidUtf8(std::string_view s)
{
    std::size_t i = 0;
    while (i < s.size())
    {
        const auto b0 = static_cast<unsigned char>(s[i]);
        if (b0 < 0x80)
        {
            ++i;
            continue;
        }
        std::size_t len = 0;
        if ((b0 & 0xE0u) == 0xC0u && b0 >= 0xC2u)
            len = 2;
        else if ((b0 & 0xF0u) == 0xE0u)
            len = 3;
        else if ((b0 & 0xF8u) == 0xF0u && b0 <= 0xF4u)
            len = 4;
        else
            return false;

        if (i + len > s.size())
            return false;
        for (std::size_t j = 1; j < len; ++j)
        {
            if ((static_cast<unsigned char>(s[i + j]) & 0xC0u) != 0x80u)
                return false;
        }
        i += len;
    }
    return true;
}

std::string RepeatLines(std::size_t count, std::string_view lineEnding = "\n")
{
    std::string out;
    for (std::size_t i = 0; i < count; ++i)
    {
        out += "line_" + std::to_string(i + 1);
        if (i + 1 < count)
            out += lineEnding;
    }
    return out;
}

void test_empty_and_short_passthrough()
{
    CHECK_STR(TruncateAlertMessage(""), "");
    CHECK_STR(TruncateAlertMessage("", 0, 0), "");

    const std::string shortMsg = "Assertion failed\nExpression: ptr != nullptr";
    CHECK_STR(TruncateAlertMessage(shortMsg), shortMsg);

    // Exactly 16 lines (15 newlines) and <= 1024 bytes passes through unchanged.
    const std::string exact16 = RepeatLines(16);
    CHECK_STR(TruncateAlertMessage(exact16), exact16);

    // 16 lines with a trailing newline at the very end also fits within 16 lines.
    const std::string exact16Trailing = exact16 + "\n";
    CHECK_STR(TruncateAlertMessage(exact16Trailing), exact16Trailing);

    // Exactly 1024 bytes on a single line passes through unchanged.
    const std::string exact1024(1024, 'x');
    CHECK_STR(TruncateAlertMessage(exact1024), exact1024);
}

void test_line_limit_and_crlf_trim()
{
    // 17 lines exceeds default 16-line limit.
    const std::string lines17 = RepeatLines(17);
    const std::string expected16 = RepeatLines(16) + std::string(kMarker);
    CHECK_STR(TruncateAlertMessage(lines17), expected16);

    // CRLF line endings trim the trailing '\r' before appending the marker.
    const std::string crlf17 = RepeatLines(17, "\r\n");
    const std::string expectedCrlf16 = RepeatLines(16, "\r\n") + std::string(kMarker);
    CHECK_STR(TruncateAlertMessage(crlf17), expectedCrlf16);
}

void test_single_line_byte_limit()
{
    const std::string longLine(1500, 'A');
    const std::string truncated = TruncateAlertMessage(longLine);
    const std::string expected = std::string(1024, 'A') + std::string(kMarker);
    CHECK_STR(truncated, expected);

    // Trailing '\r' right at a byte cut is also trimmed cleanly.
    const std::string withCr = "abcd\r\nefgh";
    CHECK_STR(TruncateAlertMessage(withCr, 16, 5), std::string("abcd") + std::string(kMarker));
}

void test_utf8_boundary_safety()
{
    struct Utf8Case
    {
        std::string_view input;
        std::size_t maxBytes;
        std::string_view expectedPrefix;
    };

    // 2-byte Cyrillic ('\xD0\x96'), 3-byte Euro ('\xE2\x82\xAC'), 4-byte emoji ('\xF0\x9F\x98\x80').
    const Utf8Case cases[] = {
        {"a\xD0\x96"
         "b",
         2, "a"},
        {"a\xD0\x96"
         "b",
         3, "a\xD0\x96"},
        {"a\xE2\x82\xAC"
         "b",
         2, "a"},
        {"a\xE2\x82\xAC"
         "b",
         3, "a"},
        {"a\xE2\x82\xAC"
         "b",
         4, "a\xE2\x82\xAC"},
        {"a\xF0\x9F\x98\x80"
         "b",
         2, "a"},
        {"a\xF0\x9F\x98\x80"
         "b",
         3, "a"},
        {"a\xF0\x9F\x98\x80"
         "b",
         4, "a"},
        {"a\xF0\x9F\x98\x80"
         "b",
         5, "a\xF0\x9F\x98\x80"},
        {"\xF0\x9F\x98\x80z", 1, ""},
        {"\xF0\x9F\x98\x80z", 3, ""},
    };

    for (const auto& c : cases)
    {
        const std::string out = TruncateAlertMessage(c.input, 16, c.maxBytes);
        CHECK(IsValidUtf8(out));
        CHECK_STR(out, std::string(c.expectedPrefix) + std::string(kMarker));
    }

    // Long multi-byte Cyrillic buffer (> 1024 bytes) straddling default 1024-byte limit.
    std::string cyrillic;
    for (int i = 0; i < 600; ++i)
        cyrillic += "\xD0\x91"; // 1200 bytes total (2 bytes per char)
    const std::string outDefault = TruncateAlertMessage(cyrillic);
    CHECK(IsValidUtf8(outDefault));
    CHECK_STR(outDefault, cyrillic.substr(0, 1024) + std::string(kMarker));

    const std::string outOdd = TruncateAlertMessage(cyrillic, 16, 1023);
    CHECK(IsValidUtf8(outOdd));
    CHECK_STR(outOdd, cyrillic.substr(0, 1022) + std::string(kMarker));
}

void test_zero_limits_safety()
{
    CHECK_STR(TruncateAlertMessage("hello", 0, 1024), kMarker);
    CHECK_STR(TruncateAlertMessage("hello", 16, 0), kMarker);
    CHECK_STR(TruncateAlertMessage("hello", 0, 0), kMarker);
}
} // namespace

int main()
{
    test_empty_and_short_passthrough();
    test_line_limit_and_crlf_trim();
    test_single_line_byte_limit();
    test_utf8_boundary_safety();
    test_zero_limits_safety();
    return xr_test::finish("platform_alert");
}
