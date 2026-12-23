// CTest `core_mb_decode` (M2.3 #25, ported from ragnar/xray-16-legacy-gl tests/).
// Characterization test for mbhMulti2Wide (src/core/src/Text/StringConversion.cpp), the UTF-8 -> u16
// decoder of the multibyte font path. The legacy copy mirrored the algorithm; this port links
// xrCore and drives the production function. Pinned behaviour:
//   - ASCII byte -> wide char with the same value
//   - valid 2-/3-byte UTF-8 -> one BMP code point
//   - malformed bytes (CP1251 high bytes fed as UTF-8) -> DUMB fallback, one wide char per byte
//   - WidePos maps wide-char index -> starting byte offset
//   - WideStr[0] holds the length, WideStr[n + 1] the terminator

#include "common/xr_test.hpp"

#include "core/Text/StringConversion.hpp"

// --- pure ASCII -------------------------------------------------------------

static void test_ascii_passes_through()
{
    xr_wide_char wide[64] = {};
    xr_wide_char pos[64] = {};
    u16 n = mbhMulti2Wide(wide, pos, 64, "hello");
    CHECK(n == 5);
    CHECK(wide[1] == 'h');
    CHECK(wide[2] == 'e');
    CHECK(wide[3] == 'l');
    CHECK(wide[4] == 'l');
    CHECK(wide[5] == 'o');
    CHECK(pos[0] == 0); // first wide char starts at byte 0
    CHECK(pos[1] == 1); // second at byte 1
    CHECK(pos[5] == 5); // terminator slot points at end
}

// --- 2-byte cyrillic UTF-8 -------------------------------------------------

static void test_cyrillic_utf8_decodes_to_one_wide_per_letter()
{
    // "Привет" — 6 cyrillic chars, 12 UTF-8 bytes.
    const char input[] = "\xD0\x9F"  // П  U+041F
                         "\xD1\x80"  // р  U+0440
                         "\xD0\xB8"  // и  U+0438
                         "\xD0\xB2"  // в  U+0432
                         "\xD0\xB5"  // е  U+0435
                         "\xD1\x82"; // т  U+0442

    xr_wide_char wide[32] = {};
    xr_wide_char pos[32] = {};
    u16 n = mbhMulti2Wide(wide, pos, 32, input);
    CHECK(n == 6);
    CHECK(wide[1] == 0x041F);
    CHECK(wide[2] == 0x0440);
    CHECK(wide[3] == 0x0438);
    CHECK(wide[4] == 0x0432);
    CHECK(wide[5] == 0x0435);
    CHECK(wide[6] == 0x0442);
    // WidePos: wide char i sits at byte i*2.
    CHECK(pos[0] == 0);
    CHECK(pos[1] == 2);
    CHECK(pos[2] == 4);
    CHECK(pos[5] == 10);
}

// --- 3-byte UTF-8 (rest of BMP) --------------------------------------------

static void test_three_byte_utf8_decodes_to_one_wide()
{
    // U+20AC € (Euro sign) — 3 bytes E2 82 AC.
    xr_wide_char wide[16] = {};
    xr_wide_char pos[16] = {};
    u16 n = mbhMulti2Wide(wide, pos, 16, "\xE2\x82\xAC");
    CHECK(n == 1);
    CHECK(wide[1] == 0x20AC);
    CHECK(pos[0] == 0);
    CHECK(pos[1] == 3); // terminator at byte 3
}

// --- mixed ASCII + cyrillic — the autosave-name pattern --------------------

static void test_mixed_ascii_cyrillic()
{
    // "ragnar - П"
    const char input[] = "ragnar - \xD0\x9F";
    xr_wide_char wide[32] = {};
    xr_wide_char pos[32] = {};
    u16 n = mbhMulti2Wide(wide, pos, 32, input);
    CHECK(n == 10); // 9 ASCII + 1 cyrillic
    CHECK(wide[1] == 'r');
    CHECK(wide[9] == ' ');
    CHECK(wide[10] == 0x041F);
    CHECK(pos[8] == 8);   // space at byte 8
    CHECK(pos[9] == 9);   // П starts at byte 9
    CHECK(pos[10] == 11); // terminator at byte 11 (after 2-byte sequence)
}

// --- cp1251 bytes fed as UTF-8 → DUMB fallback -----------------------------

static void test_cp1251_bytes_trigger_dumb_fallback()
{
    // "прибытие" in cp1251 — 8 high bytes that don't form valid UTF-8
    // because they each start with binary 11... but lack continuation.
    const char input[] = "\xEF\xF0\xE8\xE1\xFB\xF2\xE8\xE5";

    xr_wide_char wide[32] = {};
    xr_wide_char pos[32] = {};
    u16 n = mbhMulti2Wide(wide, pos, 32, input);

    // DUMB fallback: each byte → one wide char, value == byte.
    CHECK(n == 8);
    CHECK(wide[1] == 0xEF);
    CHECK(wide[2] == 0xF0);
    CHECK(wide[3] == 0xE8);
    CHECK(wide[8] == 0xE5);
    // WidePos under DUMB: each wide char position == byte index + 1.
    CHECK(pos[0] == 1);
    CHECK(pos[7] == 8);
}

// --- empty string ----------------------------------------------------------

static void test_empty_string()
{
    xr_wide_char wide[8] = {};
    xr_wide_char pos[8] = {};
    u16 n = mbhMulti2Wide(wide, pos, 8, "");
    CHECK(n == 0);
}

// --- the legacy save name pattern (UTF-8 "Денис Федоров" prefix) -----------

static void test_legacy_save_name_decodes_clean()
{
    // "Денис" = 5 cyrillic chars, 10 UTF-8 bytes.
    const char input[] = "\xD0\x94\xD0\xB5\xD0\xBD\xD0\xB8\xD1\x81";
    xr_wide_char wide[16] = {};
    xr_wide_char pos[16] = {};
    u16 n = mbhMulti2Wide(wide, pos, 16, input);
    CHECK(n == 5);
    CHECK(wide[1] == 0x0414); // Д
    CHECK(wide[2] == 0x0435); // е
    CHECK(wide[3] == 0x043D); // н
    CHECK(wide[4] == 0x0438); // и
    CHECK(wide[5] == 0x0441); // с
}

// --- length slot and terminator (production writes both) -----------------

static void test_length_slot_and_terminator()
{
    xr_wide_char wide[16];
    std::memset(wide, 0xAB, sizeof(wide));
    u16 n = mbhMulti2Wide(wide, nullptr, 16, "ab\xD0\x9F");
    CHECK(n == 3);
    CHECK(wide[0] == 3);      // length in slot 0
    CHECK(wide[3] == 0x041F); // П
    CHECK(wide[4] == 0);      // terminator right after the last char
    CHECK(wide[5] == 0xABAB); // nothing written past the terminator
}

// --- truncated multibyte tail at the end of the string ---------------------

static void test_truncated_tail_falls_back_to_dumb()
{
    // 2-byte lead followed by the terminator: must not read past it, falls back to byte-per-char.
    xr_wide_char wide[16] = {};
    u16 n = mbhMulti2Wide(wide, nullptr, 16, "ab\xD0");
    CHECK(n == 3);
    CHECK(wide[1] == 'a');
    CHECK(wide[3] == 0xD0);

    // 3-byte lead with only one continuation byte.
    n = mbhMulti2Wide(wide, nullptr, 16, "\xE2\x82");
    CHECK(n == 2);
    CHECK(wide[1] == 0xE2);
    CHECK(wide[2] == 0x82);
}

// --- count-only mode (no output buffers) -----------------------------------

static void test_count_only()
{
    CHECK(mbhMulti2Wide(nullptr, nullptr, 0, "\xD0\x9F\xD1\x80\xD0\xB8") == 3);
    CHECK(mbhMulti2Wide(nullptr, nullptr, 0, "hello") == 5);
}

int main()
{
    std::cout << "== mbhMulti2Wide characterization tests ==\n";
    test_ascii_passes_through();
    test_cyrillic_utf8_decodes_to_one_wide_per_letter();
    test_three_byte_utf8_decodes_to_one_wide();
    test_mixed_ascii_cyrillic();
    test_cp1251_bytes_trigger_dumb_fallback();
    test_empty_string();
    test_legacy_save_name_decodes_clean();
    test_length_slot_and_terminator();
    test_truncated_tail_falls_back_to_dumb();
    test_count_only();
    return xr_test::finish("core_mb_decode");
}
