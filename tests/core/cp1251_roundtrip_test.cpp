// CTest `core_cp1251_roundtrip` (M2.3 #25).
// CP1251 -> UTF-8 -> CP1251 must be lossless for every assigned byte, checked two ways:
//  - oracle: iconv both directions;
//  - real API: xrCore StringToUTF8 / StringFromUTF8 (src/core/src/Text/StringConversion.cpp) with a
//    CP1251 ctype facet, compared byte-for-byte with iconv.
// The legacy GL tree had dedicated xr_cp1251_to_utf8 / xr_utf8_to_cp1251 helpers; this tree routes
// the same conversions through the locale-based pair above, which is what is tested here.

#include "common/cp1251.hpp"
#include "common/iconv_oracle.hpp"
#include "common/xr_test.hpp"

#include "core/Text/StringConversion.hpp"

#include <string>

namespace
{
const std::locale& Cp1251()
{
    static const std::locale locale = xr_test::MakeCp1251Locale();
    return locale;
}

std::string ToUtf8(const std::string& cp1251)
{
    const xr_string s = StringToUTF8(cp1251.c_str(), Cp1251());
    return std::string(s.data(), s.size());
}

std::string FromUtf8(const std::string& utf8)
{
    const xr_string s = StringFromUTF8(utf8.c_str(), Cp1251());
    return std::string(s.data(), s.size());
}

// Every assigned CP1251 byte 0x01..0xFF except the unassigned 0x98.
std::string AllAssignedBytes()
{
    std::string s;
    for (int b = 1; b < 256; ++b)
    {
        if (b != 0x98)
            s += static_cast<char>(b);
    }
    return s;
}

// "прибытие на Скадовск", "Денис Федоров", "Ёлка №1 «тест»" in CP1251.
const std::string kSaveName = "\xEF\xF0\xE8\xE1\xFB\xF2\xE8\xE5 \xED\xE0 \xD1\xEA\xE0\xE4\xEE\xE2\xF1\xEA";
const std::string kUserName = "\xC4\xE5\xED\xE8\xF1 \xD4\xE5\xE4\xEE\xF0\xEE\xE2";
const std::string kPunct = "\xA8\xEB\xEA\xE0 \xB9"
                           "1 \xAB\xF2\xE5\xF1\xF2\xBB";

void test_oracle_roundtrip_all_bytes()
{
    const std::string src = AllAssignedBytes();
    std::string utf8, back;
    CHECK(xr_test::IconvConvert("UTF-8", "CP1251", src, utf8));
    CHECK(xr_test::IconvConvert("CP1251", "UTF-8", utf8, back));
    CHECK_STR(back, src);
}

void test_real_api_matches_oracle_all_bytes()
{
    const std::string src = AllAssignedBytes();
    std::string oracle;
    CHECK(xr_test::IconvConvert("UTF-8", "CP1251", src, oracle));
    CHECK_STR(ToUtf8(src), oracle);
    CHECK_STR(FromUtf8(oracle), src);
}

void test_real_api_matches_oracle_real_strings()
{
    for (const std::string& src : {kSaveName, kUserName, kPunct, std::string("ragnar - quicksave")})
    {
        std::string oracle;
        CHECK(xr_test::IconvConvert("UTF-8", "CP1251", src, oracle));
        CHECK_STR(ToUtf8(src), oracle);
        CHECK_STR(FromUtf8(oracle), src);
    }
}

void test_real_api_roundtrip_without_oracle()
{
    // Runs even where iconv lacks CP1251: the facet table alone defines the mapping.
    const std::string src = AllAssignedBytes();
    CHECK_STR(FromUtf8(ToUtf8(src)), src);
    CHECK_STR(ToUtf8(kUserName), "\xD0\x94\xD0\xB5\xD0\xBD\xD0\xB8\xD1\x81 "
                                 "\xD0\xA4\xD0\xB5\xD0\xB4\xD0\xBE\xD1\x80\xD0\xBE\xD0\xB2");
    CHECK_STR(ToUtf8(""), "");
    CHECK_STR(FromUtf8(""), "");
}

void test_unassigned_0x98_becomes_replacement()
{
    // 0x98 has no Unicode mapping: it goes out as U+FFFD (EF BF BD) and comes back as the narrow()
    // default '?', never as a stray byte.
    CHECK_STR(ToUtf8("a\x98z"), "a\xEF\xBF\xBDz");
    CHECK_STR(FromUtf8("a\xEF\xBF\xBDz"), "a?z");
}

void test_utf8_outside_cp1251_narrows_to_default()
{
    // CJK, emoji and Latin-1 letters missing from CP1251 have no byte: '?' each, neighbours intact.
    CHECK_STR(FromUtf8("\xE6\x97\xA5"
                       "x"),
              "?x"); // U+65E5
    CHECK_STR(FromUtf8("\xF0\x9F\x98\x80"
                       "\xD0\x9F"),
              "?\xCF");                   // U+1F600 + П
    CHECK_STR(FromUtf8("\xC3\xA9"), "?"); // é
}

void test_malformed_utf8_does_not_eat_neighbours()
{
    // A broken sequence becomes one '?' and the following letter survives (maximal subpart rule).
    CHECK_STR(FromUtf8("\xD0"
                       "\xD0\x9F"),
              "?\xCF");
    CHECK_STR(FromUtf8("\xEF\xF0\xE8"), "???"); // CP1251 bytes fed as UTF-8
}

void test_normalize_legacy_utf8_to_cp1251()
{
    auto norm = [](const char* s) -> std::string
    {
        const xr_string r = NormalizeLegacyUtf8ToCp1251(s);
        return std::string(r.data(), r.size());
    };

    // UTF-8 "Кардан" -> CP1251 "Кардан"
    CHECK_STR(norm("\xD0\x9A\xD0\xB0\xD1\x80\xD0\xB4\xD0\xB0\xD0\xBD"), "\xCA\xE0\xF0\xE4\xE0\xED");
    // Already-CP1251 "Кардан" -> unchanged
    CHECK_STR(norm("\xCA\xE0\xF0\xE4\xE0\xED"), "\xCA\xE0\xF0\xE4\xE0\xED");
    // UTF-8 "Васька «Кабан»" -> exact CP1251
    CHECK_STR(norm("\xD0\x92\xD0\xB0\xD1\x81\xD1\x8C\xD0\xBA\xD0\xB0 "
                   "\xC2\xAB\xD0\x9A\xD0\xB0\xD0\xB1\xD0\xB0\xD0\xBD\xC2\xBB"),
              "\xC2\xE0\xF1\xFC\xEA\xE0 \xAB\xCA\xE0\xE1\xE0\xED\xBB");
    // UTF-8 "Денис Федоров" -> exact CP1251
    CHECK_STR(norm("\xD0\x94\xD0\xB5\xD0\xBD\xD0\xB8\xD1\x81 \xD0\xA4\xD0\xB5\xD0\xB4\xD0\xBE\xD1\x80\xD0\xBE\xD0\xB2"),
              kUserName);
    // Pathological 2-byte CP1251 combinations must stay untouched
    CHECK_STR(norm("\xDF\x97"), "\xDF\x97"); // "Я—"
    CHECK_STR(norm("\xC2\xAB"), "\xC2\xAB"); // "В«" (valid UTF-8 U+00AB, no Cyrillic)
    // Pure ASCII, empty, and null
    CHECK_STR(norm("Major Degtyarev"), "Major Degtyarev");
    CHECK_STR(norm(""), "");
    CHECK_STR(norm(nullptr), "");

    // Two-stage save load: server CSE_ALifeTraderAbstract::m_character_name + client CInventoryOwner::m_game_name
    const std::string utf8_kardan = "\xD0\x9A\xD0\xB0\xD1\x80\xD0\xB4\xD0\xB0\xD0\xBD";
    const std::string cp1251_kardan = "\xCA\xE0\xF0\xE4\xE0\xED";
    const std::string server_name = norm(utf8_kardan.c_str());
    CHECK_STR(server_name, cp1251_kardan);
    // Client packet carrying a second legacy UTF-8 copy (CInventoryOwner::load)
    CHECK_STR(norm(utf8_kardan.c_str()), cp1251_kardan);
    // Client packet already normalized / CP1251 stays idempotent
    CHECK_STR(norm(server_name.c_str()), cp1251_kardan);
}
} // namespace

int main()
{
    test_real_api_roundtrip_without_oracle();
    test_unassigned_0x98_becomes_replacement();
    test_utf8_outside_cp1251_narrows_to_default();
    test_malformed_utf8_does_not_eat_neighbours();
    test_normalize_legacy_utf8_to_cp1251();

    if (xr_test::IconvAvailable("UTF-8", "CP1251") && xr_test::IconvAvailable("CP1251", "UTF-8"))
    {
        test_oracle_roundtrip_all_bytes();
        test_real_api_matches_oracle_all_bytes();
        test_real_api_matches_oracle_real_strings();
    }
    else
        std::cout << "  (iconv lacks CP1251: oracle checks skipped)\n";

    return xr_test::finish("core_cp1251_roundtrip");
}
