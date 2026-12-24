// CTest `vfs_xml_encoding_test`: XML encoding detection (`XMLDocument::IsUtf8`) + UTF-8 -> CP1251
// conversion check via `StringFromUTF8(..., Cp1251Locale())`.

#include "common/temp_dir.hpp"
#include "common/xr_test.hpp"

#include "core/Text/StringConversion.hpp"
#include "vfs/XML/XMLDocument.hpp"
#include "vfs/vfs.h"

#include <filesystem>
#include <string>

namespace fs = std::filesystem;
using namespace xray::vfs;
using xr_test::TempDir;

namespace
{
// "Режим окна" in CP1251
constexpr const char* kExpectedCp1251 = "\xD0\xE5\xE6\xE8\xEC \xEE\xEA\xED\xE0";

void test_xml_encoding_detection_and_transcoding()
{
    TempDir root("vfs_xml_enc");
    CHECK(root.ok());
    if (!root.ok())
        return;

    const fs::path textRusDir = root.path() / "gamedata" / "configs" / "text" / "rus";
    const fs::path appdataDir = root.path() / "appdata";
    fs::create_directories(textRusDir);
    fs::create_directories(appdataDir);

    xr_test::WriteFile(root.path() / "fsgame.ltx", "$app_data_root$ = false| false| $fs_root$| appdata\\\r\n"
                                                   "$arch_dir$ = false| false| $fs_root$\r\n"
                                                   "$game_data$ = true| true| $fs_root$| gamedata\\\r\n"
                                                   "$game_config$ = true| false| $game_data$| configs\\\r\n");

    const std::string utf8BomXml =
        "\xEF\xBB\xBF<?xml version=\"1.0\" encoding=\"utf-8\" ?>\n"
        "<string_table>\n"
        "\t<string id=\"ui_mm_window_mode\">\n"
        "\t\t<text>\xD0\xA0\xD0\xB5\xD0\xB6\xD0\xB8\xD0\xBC \xD0\xBE\xD0\xBA\xD0\xBD\xD0\xB0</text>\n"
        "\t</string>\n"
        "</string_table>\n";
    xr_test::WriteFile(textRusDir / "utf8_bom.xml", utf8BomXml);

    RegisterCoreHooks();
    const std::string fsgame = (root.path() / "fsgame.ltx").string();
    Core.Initialize("vfs_xml_encoding_test", nullptr, /*init_fs=*/true, fsgame.c_str());

    {
        // 1. UTF-8 declaration (lowercase utf-8) -> IsUtf8() == true, transcodes to exact CP1251
        XMLDocument doc;
        const char* xmlUtf8 = "<?xml version=\"1.0\" encoding=\"utf-8\" ?>"
                              "<string_table><string id=\"ui_mm_window_mode\">"
                              "<text>\xD0\xA0\xD0\xB5\xD0\xB6\xD0\xB8\xD0\xBC \xD0\xBE\xD0\xBA\xD0\xBD\xD0\xB0</text>"
                              "</string></string_table>";
        CHECK(doc.Set(xmlUtf8, false));
        CHECK(doc.IsUtf8());
        pcstr raw = doc.Read(doc.GetRoot(), "string:text", 0, nullptr);
        CHECK(raw != nullptr);
        if (raw)
        {
            const xr_string cp1251 = StringFromUTF8(raw, Cp1251Locale());
            CHECK_STR(std::string_view(cp1251.data(), cp1251.size()), kExpectedCp1251);
        }

        // 2. Uppercase UTF-8 and UTF8 declarations -> IsUtf8() == true
        CHECK(doc.Set("<?xml version=\"1.0\" encoding=\"UTF-8\" ?><root><t>ASCII ok</t></root>", false));
        CHECK(doc.IsUtf8());
        pcstr asciiText = doc.Read(doc.GetRoot(), "t", 0, nullptr);
        CHECK(asciiText != nullptr);
        if (asciiText)
        {
            const xr_string cpAscii = StringFromUTF8(asciiText, Cp1251Locale());
            CHECK_STR(std::string_view(cpAscii.data(), cpAscii.size()), "ASCII ok");
        }

        CHECK(doc.Set("<?xml version=\"1.0\" encoding=\"UTF8\" ?><root/>", false));
        CHECK(doc.IsUtf8());

        // 3. Leading UTF-8 BOM in Set() + headerless root -> IsUtf8() == true and parses cleanly
        CHECK(doc.Set("\xEF\xBB\xBF<string_table><string "
                      "id=\"k\"><text>\xD0\xA2\xD0\xB5\xD1\x81\xD1\x82</text></string></string_table>",
                      false));
        CHECK(doc.IsUtf8());
        pcstr bomText = doc.Read(doc.GetRoot(), "string:text", 0, nullptr);
        CHECK(bomText != nullptr);
        if (bomText)
        {
            const xr_string cpBom = StringFromUTF8(bomText, Cp1251Locale());
            CHECK_STR(std::string_view(cpBom.data(), cpBom.size()), "\xD2\xE5\xF1\xF2");
        }

        // 4. Windows-1251 declaration with raw CP1251 bytes -> IsUtf8() == false, raw bytes preserved
        std::string xmlCp1251 =
            "<?xml version=\"1.0\" encoding=\"windows-1251\" ?><string_table><string id=\"id\"><text>";
        xmlCp1251 += kExpectedCp1251;
        xmlCp1251 += "</text></string></string_table>";
        CHECK(doc.Set(xmlCp1251.c_str(), false));
        CHECK(!doc.IsUtf8());
        pcstr rawCp1251 = doc.Read(doc.GetRoot(), "string:text", 0, nullptr);
        CHECK(rawCp1251 != nullptr);
        if (rawCp1251)
            CHECK_STR(rawCp1251, kExpectedCp1251);

        // 5. Headerless XML without BOM -> IsUtf8() == false
        std::string xmlHeaderless = "<string_table><string id=\"id\"><text>";
        xmlHeaderless += kExpectedCp1251;
        xmlHeaderless += "</text></string></string_table>";
        CHECK(doc.Set(xmlHeaderless.c_str(), false));
        CHECK(!doc.IsUtf8());

        // 6. VFS Load() path with UTF-8 BOM + UTF-8 declaration on disk
        XMLDocument vfsDoc;
        CHECK(vfsDoc.Load(CONFIG_PATH, "text\\rus\\utf8_bom.xml", false));
        CHECK(vfsDoc.IsUtf8());
        pcstr vfsText = vfsDoc.Read(vfsDoc.GetRoot(), "string:text", 0, nullptr);
        CHECK(vfsText != nullptr);
        if (vfsText)
        {
            const xr_string cpVfs = StringFromUTF8(vfsText, Cp1251Locale());
            CHECK_STR(std::string_view(cpVfs.data(), cpVfs.size()), kExpectedCp1251);
        }
    }

    Core._destroy();
    ClearOsRootPrefixes();
}
} // namespace

int main()
{
    test_xml_encoding_detection_and_transcoding();
    return xr_test::finish("vfs_xml_encoding_test");
}
