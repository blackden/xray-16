// CTest `platform_text_input` (M2.5 #27): pure keyboard-text and wheel helpers from
// `platform/TextInput.hpp` — trackpad scroll accumulation, control-byte filtering of
// text input, locale-independent UTF-8 -> CP1251 (cross-checked with iconv when it
// knows CP1251) and stale text-event detection.

#include "common/iconv_oracle.hpp"
#include "common/xr_test.hpp"

#include "platform/TextInput.hpp"

#include <cstdint>
#include <iostream>
#include <limits>
#include <string>

using namespace xray::platform;

namespace
{
std::string Utf8Encode(char32_t cp)
{
    std::string out;
    if (cp < 0x80)
        out += static_cast<char>(cp);
    else if (cp < 0x800)
    {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
    else if (cp < 0x10000)
    {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
    else
    {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
    return out;
}

// "Привет, мир! Ёжик" in UTF-8, spelled as bytes so the test does not depend on the
// compiler's source / execution character set.
constexpr char kPrivetUtf8[] = "\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82, "
                               "\xD0\xBC\xD0\xB8\xD1\x80! "
                               "\xD0\x81\xD0\xB6\xD0\xB8\xD0\xBA";
// The same text in CP1251.
constexpr char kPrivetCp1251[] = "\xCF\xF0\xE8\xE2\xE5\xF2, \xEC\xE8\xF0! \xA8\xE6\xE8\xEA";

void test_scroll_accumulator_trackpad()
{
    ScrollAccumulator acc;
    auto s = acc.Push(0.0f, 0.3f);
    CHECK_EQ(s.x, 0);
    CHECK_EQ(s.y, 0);
    CHECK_NEAR(acc.RestY(), 0.3, 1e-5);

    s = acc.Push(0.0f, 0.3f);
    CHECK_EQ(s.y, 0);
    CHECK_NEAR(acc.RestY(), 0.6, 1e-5);

    s = acc.Push(0.0f, 0.5f);
    CHECK_EQ(s.y, 1);
    CHECK_NEAR(acc.RestY(), 0.1, 1e-5);
    CHECK_NEAR(acc.RestX(), 0.0, 1e-6);

    // Mouse wheel notches pass through whole.
    s = acc.Push(0.0f, 3.0f);
    CHECK_EQ(s.y, 3);
    CHECK_NEAR(acc.RestY(), 0.1, 1e-5);
}

void test_scroll_accumulator_negative()
{
    ScrollAccumulator acc;
    auto s = acc.Push(-1.5f, -0.4f);
    CHECK_EQ(s.x, -1);
    CHECK_EQ(s.y, 0);
    CHECK_NEAR(acc.RestX(), -0.5, 1e-5);
    CHECK_NEAR(acc.RestY(), -0.4, 1e-5);

    s = acc.Push(-0.6f, -0.7f);
    CHECK_EQ(s.x, -1);
    CHECK_EQ(s.y, -1);
    CHECK_NEAR(acc.RestX(), -0.1, 1e-5);
    CHECK_NEAR(acc.RestY(), -0.1, 1e-5);
}

void test_scroll_accumulator_reversal()
{
    ScrollAccumulator acc;
    auto s = acc.Push(0.0f, 0.9f);
    CHECK_EQ(s.y, 0);
    CHECK_NEAR(acc.RestY(), 0.9, 1e-5);

    // Reversing drops the +0.9: no lag before scrolling the other way.
    s = acc.Push(0.0f, -0.2f);
    CHECK_EQ(s.y, 0);
    CHECK_NEAR(acc.RestY(), -0.2, 1e-5);

    s = acc.Push(0.0f, -0.9f);
    CHECK_EQ(s.y, -1);
    CHECK_NEAR(acc.RestY(), -0.1, 1e-5);

    // And back again.
    s = acc.Push(0.0f, 1.0f);
    CHECK_EQ(s.y, 1);
    CHECK_NEAR(acc.RestY(), 0.0, 1e-5);

    // A zero delta keeps the remainder; axes are independent.
    acc.Push(0.4f, 0.4f);
    s = acc.Push(0.0f, 0.0f);
    CHECK_EQ(s.x, 0);
    CHECK_EQ(s.y, 0);
    CHECK_NEAR(acc.RestX(), 0.4, 1e-5);
    CHECK_NEAR(acc.RestY(), 0.4, 1e-5);
    s = acc.Push(-0.1f, 0.7f);
    CHECK_EQ(s.x, 0);
    CHECK_EQ(s.y, 1);
    CHECK_NEAR(acc.RestX(), -0.1, 1e-5);
    CHECK_NEAR(acc.RestY(), 0.1, 1e-5);
}

void test_scroll_accumulator_reset_and_non_finite()
{
    ScrollAccumulator acc;
    acc.Push(0.7f, -0.7f);
    acc.Reset();
    CHECK_NEAR(acc.RestX(), 0.0, 1e-6);
    CHECK_NEAR(acc.RestY(), 0.0, 1e-6);
    auto s = acc.Push(0.5f, -0.5f);
    CHECK_EQ(s.x, 0);
    CHECK_EQ(s.y, 0);

    // NaN / inf deltas are ignored and do not poison the remainder.
    s = acc.Push(std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity());
    CHECK_EQ(s.x, 0);
    CHECK_EQ(s.y, 0);
    CHECK_NEAR(acc.RestX(), 0.5, 1e-5);
    CHECK_NEAR(acc.RestY(), -0.5, 1e-5);
}

void test_sanitize_text_input()
{
    CHECK_STR(SanitizeTextInput(""), "");
    CHECK_STR(SanitizeTextInput("Hello, world! 123 ~"), "Hello, world! 123 ~");

    // Every ASCII control byte 0x00..0x1F and DEL 0x7F is dropped.
    std::string controls;
    for (int b = 0x00; b < 0x20; ++b)
        controls += static_cast<char>(b);
    controls += '\x7F';
    CHECK_STR(SanitizeTextInput(controls), "");

    const std::string with_nul("a\0b", 3);
    CHECK_STR(SanitizeTextInput(with_nul), "ab");
    CHECK_STR(SanitizeTextInput("ab\x08"
                                "c"),
              "abc"); // Backspace
    CHECK_STR(SanitizeTextInput("line\r\n"), "line");
    CHECK_STR(SanitizeTextInput("\x1b"
                                "[A"),
              "[A"); // Escape
    CHECK_STR(SanitizeTextInput("del\x7F"), "del");
    CHECK_STR(SanitizeTextInput("tab\there"), "tabhere");

    // UTF-8 multi-byte sequences (all bytes >= 0x80) are untouched.
    CHECK_STR(SanitizeTextInput(kPrivetUtf8), kPrivetUtf8);
    const std::string mixed = std::string("\r") + kPrivetUtf8 + "\x08\x7F";
    CHECK_STR(SanitizeTextInput(mixed), kPrivetUtf8);
}

void test_utf8_to_cp1251_ascii_and_cyrillic()
{
    CHECK_STR(Utf8ToCp1251(""), "");
    CHECK_STR(Utf8ToCp1251("Hello, Zone! 0123456789 ~"), "Hello, Zone! 0123456789 ~");
    CHECK_STR(Utf8ToCp1251(kPrivetUtf8), kPrivetCp1251);

    // Full alphabet: А..Я -> 0xC0..0xDF, а..я -> 0xE0..0xFF, Ё -> 0xA8, ё -> 0xB8.
    std::string upper_utf8, upper_cp, lower_utf8, lower_cp;
    for (char32_t cp = 0x0410; cp <= 0x042F; ++cp)
    {
        upper_utf8 += Utf8Encode(cp);
        upper_cp += static_cast<char>(0xC0 + (cp - 0x0410));
        lower_utf8 += Utf8Encode(cp + 0x20);
        lower_cp += static_cast<char>(0xE0 + (cp - 0x0410));
    }
    CHECK_STR(Utf8ToCp1251(upper_utf8), upper_cp);
    CHECK_STR(Utf8ToCp1251(lower_utf8), lower_cp);
    CHECK_STR(Utf8ToCp1251("\xD0\x81"), "\xA8"); // Ё
    CHECK_STR(Utf8ToCp1251("\xD1\x91"), "\xB8"); // ё

    // Some non-letter CP1251 high bytes.
    CHECK_STR(Utf8ToCp1251("\xE2\x82\xAC"), "\x88");         // € U+20AC
    CHECK_STR(Utf8ToCp1251("\xE2\x84\x96"), "\xB9");         // № U+2116
    CHECK_STR(Utf8ToCp1251("\xC2\xAB\xC2\xBB"), "\xAB\xBB"); // « »
}

void test_utf8_to_cp1251_fallback()
{
    // Code points without a CP1251 byte: one fallback each.
    CHECK_STR(Utf8ToCp1251("\xE4\xB8\xAD"), "?");     // 中 U+4E2D
    CHECK_STR(Utf8ToCp1251("\xF0\x9F\x98\x80"), "?"); // 😀 U+1F600
    CHECK_STR(Utf8ToCp1251("\xC3\xA9"), "?");         // é U+00E9
    CHECK_STR(Utf8ToCp1251("a\xE4\xB8\xAD"
                           "b"),
              "a?b");
    CHECK_STR(Utf8ToCp1251("\xE4\xB8\xAD", '_'), "_"); // custom fallback

    // Malformed UTF-8: one fallback per maximal ill-formed subpart.
    CHECK_STR(Utf8ToCp1251("\xFF"), "?"); // invalid lead
    CHECK_STR(Utf8ToCp1251("\x80"), "?"); // lone continuation
    CHECK_STR(Utf8ToCp1251("\xD0"), "?"); // truncated at end
    CHECK_STR(Utf8ToCp1251("a\xD0"
                           "b"),
              "a?b");                                    // truncated before ASCII
    CHECK_STR(Utf8ToCp1251("\xC0\xAF"), "??");           // overlong '/'
    CHECK_STR(Utf8ToCp1251("\xE0\x80\xAF"), "???");      // overlong 3-byte
    CHECK_STR(Utf8ToCp1251("\xED\xA0\x80"), "???");      // UTF-16 surrogate U+D800
    CHECK_STR(Utf8ToCp1251("\xF4\x90\x80\x80"), "????"); // above U+10FFFF
    CHECK_STR(Utf8ToCp1251("\xE2\x82"
                           "\xD0\x81"),
              "?\xA8"); // truncated €, then Ё
}

void test_utf8_to_cp1251_matches_iconv()
{
    // Every CP1251 byte iconv can decode must come back from Utf8ToCp1251 unchanged.
    int checked = 0;
    for (int b = 0x01; b <= 0xFF; ++b)
    {
        const char in = static_cast<char>(b);
        std::string utf8;
        if (!xr_test::IconvConvert("UTF-8", "CP1251", std::string_view(&in, 1), utf8))
            continue; // e.g. 0x98 is unassigned
        const std::string back = Utf8ToCp1251(utf8);
        CHECK_STR(back, std::string(1, in));
        if (back != std::string(1, in))
            std::cerr << "  byte 0x" << std::hex << b << std::dec << " (U+" << std::hex
                      << static_cast<unsigned>(xr_test::FirstCodePoint(utf8)) << std::dec << ")\n";
        ++checked;
    }
    CHECK(checked >= 0xFE); // all bytes but 0x98

    // And the reverse direction on the sample text.
    std::string oracle;
    CHECK(xr_test::IconvConvert("CP1251", "UTF-8", kPrivetUtf8, oracle));
    CHECK_STR(Utf8ToCp1251(kPrivetUtf8), oracle);
}

void test_is_stale_text_event()
{
    // Never changed: nothing is stale.
    CHECK(!IsStaleTextEvent(0, 0));
    CHECK(!IsStaleTextEvent(123, 0));

    CHECK(IsStaleTextEvent(100, 200)); // queued before the start/stop
    CHECK(IsStaleTextEvent(200, 200)); // same tick counts as before
    CHECK(IsStaleTextEvent(0, 1));
    CHECK(!IsStaleTextEvent(201, 200));
    CHECK(!IsStaleTextEvent(std::numeric_limits<std::uint64_t>::max(), 200));

    static_assert(!IsStaleTextEvent(5, 0));
    static_assert(IsStaleTextEvent(5, 5));
}
} // namespace

int main()
{
    test_scroll_accumulator_trackpad();
    test_scroll_accumulator_negative();
    test_scroll_accumulator_reversal();
    test_scroll_accumulator_reset_and_non_finite();
    test_sanitize_text_input();
    test_utf8_to_cp1251_ascii_and_cyrillic();
    test_utf8_to_cp1251_fallback();
    if (xr_test::IconvAvailable("UTF-8", "CP1251") && xr_test::IconvAvailable("CP1251", "UTF-8"))
        test_utf8_to_cp1251_matches_iconv();
    else
        std::cout << "  (iconv lacks CP1251: oracle cross-check skipped)\n";
    test_is_stale_text_event();
    return xr_test::finish("platform_text_input");
}
