// CTest `core_safe_append` (M2.3 #25).
// Appending converted text into fixed-size engine buffers must stay in bounds and keep the bytes
// intact. Covered with the real xrCore API (StringToUTF8 / StringFromUTF8, strconcat, xr_strcpy,
// xr_strcat, bounded _CopyVal) and iconv as the oracle for the expected bytes:
//  - convert-then-append == append-then-convert (UTF-8 is a concatenative encoding);
//  - exact-fit appends into heap buffers of exactly `len + 1` bytes (ASan catches a 1-byte overrun);
//  - a bounded copy that truncates in the middle of a UTF-8 sequence stays NUL-terminated, and
//    decoding the truncated tail yields one '?' instead of an over-read.

#include "common/cp1251.hpp"
#include "common/iconv_oracle.hpp"
#include "common/xr_test.hpp"

#include "core/Text/StringConversion.hpp"
#include "core/xr_trims.h"

#include <memory>
#include <string>

namespace
{
const std::locale& Cp1251()
{
    static const std::locale locale = xr_test::MakeCp1251Locale();
    return locale;
}

std::string ToUtf8(const char* cp1251)
{
    const xr_string s = StringToUTF8(cp1251, Cp1251());
    return std::string(s.data(), s.size());
}

std::string FromUtf8(const char* utf8)
{
    const xr_string s = StringFromUTF8(utf8, Cp1251());
    return std::string(s.data(), s.size());
}

// Heap buffer of exactly `n` bytes so ASan reports any write or read past it.
std::unique_ptr<char[]> ExactBuffer(size_t n)
{
    auto buf = std::make_unique<char[]>(n);
    std::memset(buf.get(), 0x5A, n);
    return buf;
}

const char* const kPieces[] = {
    "\xD1\xEE\xF5\xF0\xE0\xED\xE5\xED\xE8\xE5", // "Сохранение"
    " - ",
    "\xEF\xF0\xE8\xE1\xFB\xF2\xE8\xE5", // "прибытие"
    " #3 ",
    "\xA8\xEB\xEA\xE0", // "Ёлка"
};

void test_convert_then_append_equals_append_then_convert()
{
    std::string whole_cp1251;
    std::string appended_utf8;
    for (const char* piece : kPieces)
    {
        whole_cp1251 += piece;
        appended_utf8 += ToUtf8(piece);
    }
    CHECK_STR(appended_utf8, ToUtf8(whole_cp1251.c_str()));
    CHECK_STR(FromUtf8(appended_utf8.c_str()), whole_cp1251);

    std::string oracle;
    if (xr_test::IconvConvert("UTF-8", "CP1251", whole_cp1251, oracle))
        CHECK_STR(appended_utf8, oracle);
}

void test_strconcat_exact_fit()
{
    const std::string a = ToUtf8(kPieces[0]);
    const std::string b = ToUtf8(kPieces[2]);
    const size_t need = a.size() + 3 + b.size() + 1;
    auto buf = ExactBuffer(need);
    const pstr res = strconcat(need, buf.get(), a.c_str(), " - ", b.c_str());
    CHECK(res == buf.get());
    CHECK_STR(buf.get(), a + " - " + b);
    CHECK(buf[need - 1] == '\0');
}

void test_xr_strcpy_strcat_exact_fit()
{
    const std::string a = ToUtf8(kPieces[0]);
    const std::string b = ToUtf8(kPieces[4]);
    const size_t need = a.size() + b.size() + 1;
    auto buf = ExactBuffer(need);
    xr_strcpy(buf.get(), need, a.c_str());
    CHECK_STR(buf.get(), a);
    xr_strcat(buf.get(), need, b.c_str());
    CHECK_STR(buf.get(), a + b);
    CHECK(buf[need - 1] == '\0');
    CHECK_STR(FromUtf8(buf.get()), std::string(kPieces[0]) + kPieces[4]);
}

void test_bounded_copy_truncates_mid_sequence_safely()
{
    // "Привет" is 12 UTF-8 bytes; a 6-byte buffer holds 5 bytes = "Пр" + the lead byte of "и".
    const std::string utf8 = ToUtf8("\xCF\xF0\xE8\xE2\xE5\xF2");
    CHECK(utf8.size() == 12u);
    auto buf = ExactBuffer(6);
    _CopyVal(utf8.c_str(), buf.get(), 6, ',');
    CHECK(buf[5] == '\0');
    CHECK(std::strlen(buf.get()) == 5u);
    // Decoding the cut tail: "Пр" survive, the dangling lead becomes a single '?'.
    CHECK_STR(FromUtf8(buf.get()), "\xCF\xF0?");
}

void test_bounded_copy_stops_at_separator_in_utf8()
{
    const std::string list = ToUtf8("\xCF\xF0\xE8\xE2\xE5\xF2,\xEC\xE8\xF0"); // "Привет,мир"
    auto buf = ExactBuffer(13);
    _CopyVal(list.c_str(), buf.get(), 13, ',');
    CHECK_STR(FromUtf8(buf.get()), "\xCF\xF0\xE8\xE2\xE5\xF2");
}

void test_xr_string_append_growth()
{
    // Repeated appends through xr_string (xr_allocator) reallocate many times: content must match.
    xr_string acc;
    std::string expected;
    for (int i = 0; i < 200; ++i)
    {
        const char* piece = kPieces[i % std::size(kPieces)];
        acc += StringToUTF8(piece, Cp1251());
        expected += ToUtf8(piece);
    }
    CHECK_STR(std::string_view(acc.data(), acc.size()), expected);
}
} // namespace

int main()
{
    test_convert_then_append_equals_append_then_convert();
    test_strconcat_exact_fit();
    test_xr_strcpy_strcat_exact_fit();
    test_bounded_copy_truncates_mid_sequence_safely();
    test_bounded_copy_stops_at_separator_in_utf8();
    test_xr_string_append_growth();
    return xr_test::finish("core_safe_append");
}
