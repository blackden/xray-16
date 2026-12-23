// CTest `core_cp1251_codepoint` (M2.3 #25, ported from ragnar/xray-16-legacy-gl tests/).
// Pins the Windows-1251 -> Unicode table (tests/common/cp1251.hpp) and cross-checks it twice:
//  1. against iconv, the independent source of truth for the CP1251 mapping;
//  2. against xrCore StringToUTF8 driven by a CP1251 ctype facet: every byte must come out as the
//     UTF-8 encoding of its table code point (the real `core` encoder, not a mirror).

#include "common/cp1251.hpp"
#include "common/iconv_oracle.hpp"
#include "common/xr_test.hpp"

#include "core/Text/StringConversion.hpp"

using xr_test::kCp1251ToUnicode;

namespace
{
void test_ascii_identity()
{
    for (int b = 0; b < 0x80; ++b)
        CHECK(kCp1251ToUnicode[b] == static_cast<char16_t>(b));
}

void test_cyrillic_uppercase_block()
{
    // 0xC0..0xDF -> U+0410..U+042F (А..Я)
    for (int b = 0xC0; b <= 0xDF; ++b)
        CHECK(kCp1251ToUnicode[b] == static_cast<char16_t>(0x0410 + (b - 0xC0)));
}

void test_cyrillic_lowercase_block()
{
    // 0xE0..0xFF -> U+0430..U+044F (а..я)
    for (int b = 0xE0; b <= 0xFF; ++b)
        CHECK(kCp1251ToUnicode[b] == static_cast<char16_t>(0x0430 + (b - 0xE0)));
}

void test_specific_letters_from_real_save_names()
{
    // "прибытие": letters that appeared in autosave name regressions.
    CHECK(kCp1251ToUnicode[0xEF] == 0x043F); // п
    CHECK(kCp1251ToUnicode[0xF0] == 0x0440); // р
    CHECK(kCp1251ToUnicode[0xE8] == 0x0438); // и
    CHECK(kCp1251ToUnicode[0xE1] == 0x0431); // б
    CHECK(kCp1251ToUnicode[0xFB] == 0x044B); // ы
    CHECK(kCp1251ToUnicode[0xF2] == 0x0442); // т
    CHECK(kCp1251ToUnicode[0xE5] == 0x0435); // е
    // Ukrainian letters (ukr/pol localizations)
    CHECK(kCp1251ToUnicode[0xAF] == 0x0407); // Ї
    CHECK(kCp1251ToUnicode[0xBF] == 0x0457); // ї
    // Yo
    CHECK(kCp1251ToUnicode[0xA8] == 0x0401); // Ё
    CHECK(kCp1251ToUnicode[0xB8] == 0x0451); // ё
}

void test_high_punct_mappings()
{
    CHECK(kCp1251ToUnicode[0x80] == 0x0402); // Ђ
    CHECK(kCp1251ToUnicode[0x88] == 0x20AC); // €
    CHECK(kCp1251ToUnicode[0xAB] == 0x00AB); // «
    CHECK(kCp1251ToUnicode[0xBB] == 0x00BB); // »
    CHECK(kCp1251ToUnicode[0xB9] == 0x2116); // №
}

void test_unassigned_byte_98()
{
    // CP1251 leaves 0x98 unassigned: the table holds U+FFFD instead of a stray BMP code point.
    CHECK(kCp1251ToUnicode[0x98] == 0xFFFD);
}

void test_table_matches_iconv()
{
    int mismatches = 0;
    for (int b = 1; b < 256; ++b)
    {
        const char in[1] = {static_cast<char>(b)};
        std::string utf8;
        if (!xr_test::IconvConvert("UTF-8", "CP1251", std::string_view(in, 1), utf8))
        {
            // iconv rejected this byte: the table must hold the placeholder.
            if (kCp1251ToUnicode[b] != 0xFFFD)
            {
                std::cerr << "  byte 0x" << std::hex << b << ": iconv rejected, table has U+"
                          << static_cast<unsigned>(kCp1251ToUnicode[b]) << std::dec << "\n";
                ++mismatches;
            }
            continue;
        }
        const char32_t cp = xr_test::FirstCodePoint(utf8);
        if (cp != static_cast<char32_t>(kCp1251ToUnicode[b]))
        {
            std::cerr << "  byte 0x" << std::hex << b << ": iconv U+" << static_cast<unsigned>(cp) << ", table U+"
                      << static_cast<unsigned>(kCp1251ToUnicode[b]) << std::dec << "\n";
            ++mismatches;
        }
    }
    CHECK_EQ(mismatches, 0);
}

void test_xrcore_string_to_utf8_matches_table()
{
    const std::locale cp1251 = xr_test::MakeCp1251Locale();
    int mismatches = 0;
    for (int b = 1; b < 256; ++b)
    {
        const char in[2] = {static_cast<char>(b), 0};
        const xr_string utf8 = StringToUTF8(in, cp1251);
        const char32_t cp = xr_test::FirstCodePoint(std::string_view(utf8.data(), utf8.size()));
        if (cp != static_cast<char32_t>(kCp1251ToUnicode[b]))
        {
            std::cerr << "  byte 0x" << std::hex << b << ": StringToUTF8 U+" << static_cast<unsigned>(cp)
                      << ", table U+" << static_cast<unsigned>(kCp1251ToUnicode[b]) << std::dec << "\n";
            ++mismatches;
        }
    }
    CHECK_EQ(mismatches, 0);
}

// core's own Cp1251Locale() (clipboard, #27) agrees with the reference table both ways.
void test_core_cp1251_locale_matches_table()
{
    const std::locale& cp1251 = Cp1251Locale();
    int mismatches = 0;
    for (int b = 1; b < 256; ++b)
    {
        const char in[2] = {static_cast<char>(b), 0};
        const xr_string utf8 = StringToUTF8(in, cp1251);
        const char32_t cp = xr_test::FirstCodePoint(std::string_view(utf8.data(), utf8.size()));
        const xr_string back = StringFromUTF8(utf8.c_str(), cp1251);
        const bool unassigned = kCp1251ToUnicode[b] == 0xFFFD;
        if (cp != static_cast<char32_t>(kCp1251ToUnicode[b]) || back.size() != 1 ||
            back[0] != (unassigned ? '?' : in[0]))
        {
            std::cerr << "  byte 0x" << std::hex << b << ": Cp1251Locale U+" << static_cast<unsigned>(cp) << std::dec
                      << "\n";
            ++mismatches;
        }
    }
    CHECK_EQ(mismatches, 0);

    // "Привет, мир" from a UTF-8 clipboard, and characters CP1251 lacks.
    CHECK(StringFromUTF8("\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82, \xD0\xBC\xD0\xB8\xD1\x80", cp1251) ==
          "\xCF\xF0\xE8\xE2\xE5\xF2, \xEC\xE8\xF0");
    CHECK(StringFromUTF8("a\xE4\xB8\xADz", cp1251) == "a?z");      // U+4E2D
    CHECK(StringFromUTF8("\xF0\x9F\x98\x80", cp1251) == "?");      // U+1F600
    CHECK(StringToUTF8("\xB8\xA8", cp1251) == "\xD1\x91\xD0\x81"); // ёЁ
}
} // namespace

int main()
{
    test_ascii_identity();
    test_cyrillic_uppercase_block();
    test_cyrillic_lowercase_block();
    test_specific_letters_from_real_save_names();
    test_high_punct_mappings();
    test_unassigned_byte_98();
    test_xrcore_string_to_utf8_matches_table();
    test_core_cp1251_locale_matches_table();

    if (xr_test::IconvAvailable("UTF-8", "CP1251"))
        test_table_matches_iconv();
    else
        std::cout << "  (iconv lacks CP1251: oracle cross-check skipped)\n";

    return xr_test::finish("core_cp1251_codepoint");
}
