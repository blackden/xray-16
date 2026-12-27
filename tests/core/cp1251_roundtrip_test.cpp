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

void test_normalize_to_utf8()
{
    auto norm = [](const char* s) -> std::string
    {
        const xr_string r = NormalizeToUtf8(s);
        return std::string(r.data(), r.size());
    };

    // Empty, null, pure ASCII (preserving control bytes like GAME_ACTION_MARK)
    CHECK_STR(norm(nullptr), "");
    CHECK_STR(norm(""), "");
    CHECK_STR(norm("Major Degtyarev"), "Major Degtyarev");
    CHECK_STR(norm("\x01"
                   "use\x07"),
              "\x01"
              "use\x07");

    // Valid printable UTF-8: Russian, French, Ukrainian (Ґ/ґ), em-dash, emoji
    const std::string utf8_ru = "\xD0\x9F\xD1\x80\xD0\xB8\xD0\xBF\xD1\x8F\xD1\x82\xD1\x8C"; // Припять
    const std::string utf8_fr = "caf\xC3\xA9";                                              // café
    const std::string utf8_uk = "\xD2\x90\xD0\xB0\xD0\xBD\xD0\xBE\xD0\xBA";                 // Ґанок
    const std::string utf8_emoji = "\xF0\x9F\x98\x80";                                      // U+1F600
    CHECK_STR(norm(utf8_ru.c_str()), utf8_ru);
    CHECK_STR(norm(utf8_fr.c_str()), utf8_fr);
    CHECK_STR(norm(utf8_uk.c_str()), utf8_uk);
    CHECK_STR(norm(utf8_emoji.c_str()), utf8_emoji);

    // Pathological CP1251 2-byte collision words must decode as CP1251 -> UTF-8
    CHECK_STR(norm("\xCF\xB8\xF2\xF0"), "\xD0\x9F\xD1\x91\xD1\x82\xD1\x80");             // "Пётр"
    CHECK_STR(norm("\xD1\xB8\xEC\xE3\xE0"), "\xD0\xA1\xD1\x91\xD0\xBC\xD0\xB3\xD0\xB0"); // "Сёмга"
    CHECK_STR(norm("\xDF\x97"), "\xD0\xAF\xE2\x80\x94");                                 // "Я—"
    CHECK_STR(norm("\xDF\xBB"), "\xD0\xAF\xC2\xBB");                                     // "Я»"
    // Full CP1251 sentence containing "В»" (0xC2 0xBB) must stay CP1251 throughout
    CHECK_STR(norm("\xAB\xC1\xF3\xED\xEA\xE5\xF0 \xF3\xF7\xB8\xED\xFB\xF5 \x97 "
                   "\xE3\xF0\xF3\xEF\xEF\xE0 \xC2\xBB"),
              "\xC2\xAB\xD0\x91\xD1\x83\xD0\xBD\xD0\xBA\xD0\xB5\xD1\x80 "
              "\xD1\x83\xD1\x87\xD1\x91\xD0\xBD\xD1\x8B\xD1\x85 \xE2\x80\x94 "
              "\xD0\xB3\xD1\x80\xD1\x83\xD0\xBF\xD0\xBF\xD0\xB0 \xD0\x92\xC2\xBB");

    // Unassigned CP1251 byte 0x98 -> '?'
    CHECK_STR(norm("a\x98\xCF"), "a?\xD0\x9F");

    // Mixed CP1251 + UTF-8 concatenation: CP1251("Тайник: ") + UTF8("Путь в Припять")
    const std::string mixed = "\xD2\xE0\xE9\xED\xE8\xEA: "
                              "\xD0\x9F\xD1\x83\xD1\x82\xD1\x8C \xD0\xB2 "
                              "\xD0\x9F\xD1\x80\xD0\xB8\xD0\xBF\xD1\x8F\xD1\x82\xD1\x8C";
    const std::string expected_mixed = "\xD0\xA2\xD0\xB0\xD0\xB9\xD0\xBD\xD0\xB8\xD0\xBA: "
                                       "\xD0\x9F\xD1\x83\xD1\x82\xD1\x8C \xD0\xB2 "
                                       "\xD0\x9F\xD1\x80\xD0\xB8\xD0\xBF\xD1\x8F\xD1\x82\xD1\x8C";
    CHECK_STR(norm(mixed.c_str()), expected_mixed);
    // Idempotent once normalized
    CHECK_STR(norm(expected_mixed.c_str()), expected_mixed);

    // U+FFFD and C1 controls are rejected as printable UTF-8 and treated as CP1251 bytes
    CHECK_STR(norm("\xC2\x85"), "\xD0\x92\xE2\x80\xA6"); // CP1251 'В' + '…'
}

void test_decode_utf8_or_cp1251_to_wide()
{
    xr_wide_char wstr[64]{};
    xr_wide_char wpos[64]{};

    // Null / empty / tiny WideStrSize safety
    CHECK(DecodeUtf8OrCp1251ToWide(wstr, wpos, 64, nullptr) == 0);
    CHECK(DecodeUtf8OrCp1251ToWide(wstr, wpos, 64, "") == 0);
    wstr[0] = 0x1234;
    wpos[0] = 0x5678;
    CHECK(DecodeUtf8OrCp1251ToWide(wstr, wpos, 0, "abc") == 0);
    CHECK(DecodeUtf8OrCp1251ToWide(wstr, wpos, 1, "abc") == 0);
    CHECK(wstr[0] == 0x1234 && wpos[0] == 0x5678); // no OOB write

    // Count-only mode
    CHECK(DecodeUtf8OrCp1251ToWide(nullptr, nullptr, 0, "abc") == 3);
    CHECK(DecodeUtf8OrCp1251ToWide(nullptr, nullptr, 0, "\xD0\x9F\xD1\x80") == 2); // Пр UTF-8

    // ASCII
    const u16 n_ascii = DecodeUtf8OrCp1251ToWide(wstr, wpos, 64, "Hi!");
    CHECK(n_ascii == 3 && wstr[0] == 3 && wstr[4] == 0);
    CHECK(wstr[1] == 'H' && wstr[2] == 'i' && wstr[3] == '!');
    CHECK(wpos[0] == 0 && wpos[1] == 1 && wpos[2] == 2 && wpos[3] == 3);

    // UTF-8 with non-BMP emoji (becomes U+FFFD, exact byte offset preserved)
    const char* utf8_em = "\xF0\x9F\x98\x80"
                          "x";
    const u16 n_em = DecodeUtf8OrCp1251ToWide(wstr, wpos, 64, utf8_em);
    CHECK(n_em == 2 && wstr[0] == 2 && wstr[3] == 0);
    CHECK(wstr[1] == 0xFFFD && wstr[2] == 'x');
    CHECK(wpos[0] == 0 && wpos[1] == 4 && wpos[2] == 5);

    // CP1251 "Пётр" -> U+041F U+0451 U+0442 U+0440
    const u16 n_cp = DecodeUtf8OrCp1251ToWide(wstr, wpos, 64, "\xCF\xB8\xF2\xF0");
    CHECK(n_cp == 4 && wstr[0] == 4 && wstr[5] == 0);
    CHECK(wstr[1] == 0x041F && wstr[2] == 0x0451 && wstr[3] == 0x0442 && wstr[4] == 0x0440);
    CHECK(wpos[0] == 0 && wpos[1] == 1 && wpos[2] == 2 && wpos[3] == 3 && wpos[4] == 4);

    // Mixed CP1251("Тайник: ") + UTF8("Путь в Припять") with exact 0-based byte offsets
    const char* mixed = "\xD2\xE0\xE9\xED\xE8\xEA: "
                        "\xD0\x9F\xD1\x83\xD1\x82\xD1\x8C \xD0\xB2 "
                        "\xD0\x9F\xD1\x80\xD0\xB8\xD0\xBF\xD1\x8F\xD1\x82\xD1\x8C";
    const u16 n_mix = DecodeUtf8OrCp1251ToWide(wstr, wpos, 64, mixed);
    CHECK(n_mix == 22 && wstr[0] == 22 && wstr[23] == 0);
    CHECK(wstr[1] == 0x0422 && wstr[6] == 0x043A && wstr[7] == ':' && wstr[8] == ' ');
    CHECK(wstr[9] == 0x041F && wstr[12] == 0x044C && wstr[14] == 0x0432 && wstr[16] == 0x041F && wstr[22] == 0x044C);
    CHECK(wpos[0] == 0 && wpos[5] == 5 && wpos[6] == 6 && wpos[7] == 7);
    CHECK(wpos[8] == 8 && wpos[9] == 10 && wpos[10] == 12 && wpos[11] == 14);
    CHECK(wpos[12] == 16 && wpos[13] == 17 && wpos[14] == 19 && wpos[15] == 20 && wpos[22] == 34);

    // Clamp at WideStrSize - 2 (WideStrSize == 5 -> max 3 chars)
    const u16 n_clamp = DecodeUtf8OrCp1251ToWide(wstr, wpos, 5, "\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2");
    CHECK(n_clamp == 3 && wstr[0] == 3 && wstr[4] == 0);
    CHECK(wpos[0] == 0 && wpos[1] == 2 && wpos[2] == 4 && wpos[3] == 6);
}

void test_unicode_to_cp1251_fallback_and_word_char()
{
    CHECK(UnicodeToCp1251Fallback('A') == 'A');
    CHECK(UnicodeToCp1251Fallback(0x041F) == 0xCF); // П
    CHECK(UnicodeToCp1251Fallback(0x0451) == 0xB8); // ё
    CHECK(UnicodeToCp1251Fallback(0x2116) == 0xB9); // №
    CHECK(UnicodeToCp1251Fallback(0x00E9) == '?');  // é (unmapped in CP1251)
    CHECK(UnicodeToCp1251Fallback(0xFFFD) == '?');

    CHECK(IsWordCharacter('0'));
    CHECK(IsWordCharacter('Z'));
    CHECK(IsWordCharacter('z'));
    CHECK(IsWordCharacter(0x00E9));  // é (Latin-1)
    CHECK(!IsWordCharacter(0x00D7)); // × excluded
    CHECK(!IsWordCharacter(0x00F7)); // ÷ excluded
    CHECK(IsWordCharacter(0x041F));  // П (Cyrillic)
    CHECK(IsWordCharacter(0x0490));  // Ґ (Cyrillic)
    CHECK(IsWordCharacter(0xFF21));  // fullwidth A
    CHECK(!IsWordCharacter(' '));
    CHECK(!IsWordCharacter('.'));
}
} // namespace

int main()
{
    test_real_api_roundtrip_without_oracle();
    test_unassigned_0x98_becomes_replacement();
    test_utf8_outside_cp1251_narrows_to_default();
    test_malformed_utf8_does_not_eat_neighbours();
    test_normalize_legacy_utf8_to_cp1251();
    test_normalize_to_utf8();
    test_decode_utf8_or_cp1251_to_wide();
    test_unicode_to_cp1251_fallback_and_word_char();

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
