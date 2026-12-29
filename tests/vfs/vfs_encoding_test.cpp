// CTest `vfs_encoding` (M4/vfs #41): CP1251 <-> UTF-8 path normalization on POSIX/APFS.
//  - Pure round-trips (`PathEncoding.hpp`): ASCII fast-path, separator normalization,
//    unconditional CP1251 Cyrillic + 0x80..0xBF punctuation round-trip (zero heuristic
//    false-positives on "Пё"/"Тё"/"Сё"/"Дё"/"В№1"), macOS NFD folding, registered
//    non-CP1251 OS root prefix, and invalid UTF-8 raw-byte preservation.
//  - CLocatorAPI filesystem round-trips (`TempDir`, ASan+UBSan): `FS.w_open`, NFC UTF-8
//    disk names, `FS.rescan_path`, `FS.file_list`, `FS.file_list_open`, `FS.exist`,
//    `FS.r_open`, `FS.file_rename`, `FS.file_delete`, pre-existing NFD + non-CP1251
//    `-overlaypath`, and legacy raw-CP1251 disk fallback when permitted by host FS.

#include "common/temp_dir.hpp"
#include "common/xr_test.hpp"

#include "vfs/vfs.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;
using namespace xray::vfs;
using xr_test::TempDir;

namespace
{
std::string S(const xr_string& s)
{
    return std::string(s.data(), s.size());
}

std::string ReadVfs(pcstr alias, pcstr name)
{
    IReader* r = FS.r_open(alias, name);
    if (!r)
        return "<missing>";
    std::string s(static_cast<const char*>(r->pointer()), r->length());
    FS.r_close(r);
    CHECK(r == nullptr);
    return s;
}

bool WriteVfs(pcstr alias, pcstr name, std::string_view payload)
{
    IWriter* w = FS.w_open(alias, name);
    if (!w)
        return false;
    w->w(payload.data(), static_cast<u32>(payload.size()));
    FS.w_close(w);
    return w == nullptr;
}

bool WriteVfsEx(pcstr alias, pcstr name, std::string_view payload)
{
    IWriter* w = FS.w_open_ex(alias, name);
    if (!w)
        return false;
    w->w(payload.data(), static_cast<u32>(payload.size()));
    FS.w_close(w);
    return w == nullptr;
}

bool HasDiskFile(const fs::path& dir, std::string_view utf8Filename)
{
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(dir, ec))
    {
        if (entry.path().filename().string() == utf8Filename)
            return true;
    }
    return false;
}

void test_pure_ascii_and_separators()
{
    CHECK_STR(S(ToPosixPath(nullptr)), "");
    CHECK_STR(S(ToPosixPath("")), "");
    CHECK_STR(S(FromPosixPath(nullptr)), "");
    CHECK_STR(S(FromPosixPath("")), "");
    CHECK_STR(S(Cp1251ToUtf8("")), "");
    CHECK_STR(S(Utf8ToCp1251Path("")), "");

    constexpr const char* kVfs = "gamedata\\configs\\system.ltx";
    constexpr const char* kPosix = "gamedata/configs/system.ltx";
    CHECK_STR(S(ToPosixPath(kVfs)), kPosix);
    CHECK_STR(S(FromPosixPath(kPosix)), kVfs);
    CHECK_STR(S(ToPosixNfdPath(kVfs)), kPosix);
    CHECK_STR(S(Cp1251ToUtf8(kVfs)), kVfs);
}

void test_pure_cp1251_roundtrip_and_no_false_positive()
{
    struct Pair
    {
        const char* cp1251;
        const char* utf8;
    };
    const Pair cases[] = {
        // "сейв_тест"
        {"\xF1\xE5\xE9\xE2_\xF2\xE5\xF1\xF2", "\xD1\x81\xD0\xB5\xD0\xB9\xD0\xB2_\xD1\x82\xD0\xB5\xD1\x81\xD1\x82"},
        // "Ёжик"
        {"\xA8\xE6\xE8\xEA", "\xD0\x81\xD0\xB6\xD0\xB8\xD0\xBA"},
        // "новый_скрипт"
        {"\xED\xEE\xE2\xFB\xE9_\xF1\xEA\xF0\xE8\xEF\xF2",
         "\xD0\xBD\xD0\xBE\xD0\xB2\xD1\x8B\xD0\xB9_\xD1\x81\xD0\xBA\xD1\x80\xD0\xB8\xD0\xBF\xD1\x82"},
        // Heuristic traps: valid 2-byte UTF-8 bit patterns in raw CP1251 ("Пё", "Тё", "Сё", "Дё", "В№1")
        {"\xCF\xB8", "\xD0\x9F\xD1\x91"},
        {"\xD2\xB8", "\xD0\xA2\xD1\x91"},
        {"\xD1\xB8", "\xD0\xA1\xD1\x91"},
        {"\xC4\xB8", "\xD0\x94\xD1\x91"},
        {"\xC2\xB9"
         "1",
         "\xD0\x92\xE2\x84\x96"
         "1"},
        // 0x80..0xBF punctuation/symbols (€, …, —, «, », №, ™, §, °)
        {"\x88\x85\x97\xAB\xBB\xB9\x99\xA7\xB0",
         "\xE2\x82\xAC\xE2\x80\xA6\xE2\x80\x94\xC2\xAB\xC2\xBB\xE2\x84\x96\xE2\x84\xA2\xC2\xA7\xC2\xB0"},
    };

    for (const auto& c : cases)
    {
        const xr_string utf8 = ToPosixPath(c.cp1251);
        CHECK_STR(S(utf8), c.utf8);
        CHECK_STR(S(FromPosixPath(utf8.c_str())), c.cp1251);
        CHECK_STR(S(Cp1251ToUtf8(c.cp1251)), c.utf8);
    }

    // Nested path separator + CP1251 round-trip.
    const char* nestedCp = "saves\\\xCF\xB8\\\xED\xEE\xE2\xFB\xE9_\xF1\xEA\xF0\xE8\xEF\xF2.scop";
    const char* nestedUtf8 =
        "saves/\xD0\x9F\xD1\x91/"
        "\xD0\xBD\xD0\xBE\xD0\xB2\xD1\x8B\xD0\xB9_\xD1\x81\xD0\xBA\xD1\x80\xD0\xB8\xD0\xBF\xD1\x82.scop";
    CHECK_STR(S(ToPosixPath(nestedCp)), nestedUtf8);
    CHECK_STR(S(FromPosixPath(nestedUtf8)), nestedCp);

    // Every CP1251 high byte 0x80..0xFF (except unassigned 0x98) round-trips cleanly.
    for (int b = 0x80; b <= 0xFF; ++b)
    {
        const char ch = static_cast<char>(b);
        const xr_string utf8 = Cp1251ToUtf8(std::string_view(&ch, 1));
        if (b == 0x98)
        {
            CHECK_STR(S(utf8), "\xEF\xBF\xBD"); // U+FFFD
            continue;
        }
        const xr_string back = Utf8ToCp1251Path(S(utf8));
        CHECK_STR(S(back), std::string(1, ch));
    }
}

void test_pure_nfd_folding_and_decomposition()
{
    struct NfdCase
    {
        const char* nfdUtf8;
        const char* expectedCp1251;
    };
    const NfdCase cases[] = {
        // "новыи\u0306" -> "новый"
        {"\xD0\xBD\xD0\xBE\xD0\xB2\xD1\x8B\xD0\xB8\xCC\x86", "\xED\xEE\xE2\xFB\xE9"},
        // "е\u0308жик" -> "ёжик"
        {"\xD0\xB5\xCC\x88\xD0\xB6\xD0\xB8\xD0\xBA", "\xB8\xE6\xE8\xEA"},
        // "И\u0306" -> "Й", "Е\u0308" -> "Ё"
        {"\xD0\x98\xCC\x86", "\xC9"},
        {"\xD0\x95\xCC\x88", "\xA8"},
        // Ukrainian/Belarusian/Macedonian/Serbian NFD pairs supported in CP1251
        {"\xD0\x86\xCC\x88", "\xAF"}, // Ї
        {"\xD1\x96\xCC\x88", "\xBF"}, // ї
        {"\xD0\x93\xCC\x81", "\x81"}, // Ѓ
        {"\xD0\xB3\xCC\x81", "\x83"}, // ѓ
        {"\xD0\x9A\xCC\x81", "\x8D"}, // Ќ
        {"\xD0\xBA\xCC\x81", "\x9D"}, // ќ
        {"\xD0\xA3\xCC\x86", "\xA1"}, // Ў
        {"\xD1\x83\xCC\x86", "\xA2"}, // ў
    };

    for (const auto& c : cases)
        CHECK_STR(S(FromPosixPath(c.nfdUtf8)), c.expectedCp1251);

    // ToPosixNfdPath decomposes Й/й/Ё/ё for ENOENT fallback.
    CHECK_STR(S(ToPosixNfdPath("\xED\xEE\xE2\xFB\xE9\\\xB8\xE6\xE8\xEA.scop")),
              "\xD0\xBD\xD0\xBE\xD0\xB2\xD1\x8B\xD0\xB8\xCC\x86/\xD0\xB5\xCC\x88\xD0\xB6\xD0\xB8\xD0\xBA.scop");
}

void test_pure_os_prefix_and_invalid_utf8()
{
    ClearOsRootPrefixes();

    // Non-CP1251 OS root prefix: "/Users/田中/savedgames"
    const char* osRoot = "/Users/\xE7\x94\xB0\xE4\xB8\xAD/savedgames";
    const char* vfsRoot = "\\Users\\\xE7\x94\xB0\xE4\xB8\xAD\\savedgames";
    RegisterOsRootPrefix(osRoot, osRoot);

    const char* osFile = "/Users/\xE7\x94\xB0\xE4\xB8\xAD/savedgames/\xD1\x82\xD0\xB5\xD1\x81\xD1\x82.scop";
    const char* vfsFile = "\\Users\\\xE7\x94\xB0\xE4\xB8\xAD\\savedgames\\\xF2\xE5\xF1\xF2.scop";

    CHECK_STR(S(FromPosixPath(osFile)), vfsFile);
    CHECK_STR(S(ToPosixPath(vfsFile)), osFile);
    CHECK_STR(S(ToPosixNfdPath(vfsFile)), osFile);
    CHECK_STR(S(ToPosixPath(vfsRoot)), osRoot);

    ClearOsRootPrefixes();

    // Legacy raw-CP1251 bytes on disk (invalid UTF-8 component) are preserved unchanged.
    const char* legacyRawDisk = "/saves/\xF1\xE5\xE9\xE2_\xF2\xE5\xF1\xF2.scop";
    const char* legacyVfs = "\\saves\\\xF1\xE5\xE9\xE2_\xF2\xE5\xF1\xF2.scop";
    CHECK_STR(S(FromPosixPath(legacyRawDisk)), legacyVfs);

    // Mixed valid-UTF-8 directory + invalid-UTF-8 filename component.
    const char* mixedDisk = "/\xD1\x81\xD0\xB5\xD0\xB9\xD0\xB2/\xED\xEE\xE2\xFB\xE9.scop";
    const char* mixedVfs = "\\\xF1\xE5\xE9\xE2\\\xED\xEE\xE2\xFB\xE9.scop";
    CHECK_STR(S(FromPosixPath(mixedDisk)), mixedVfs);
}

void test_locator_utf8_roundtrips()
{
    TempDir root("vfs_enc_root");
    TempDir overlayBase("vfs_enc_ov");
    CHECK(root.ok() && overlayBase.ok());
    if (!root.ok() || !overlayBase.ok())
        return;

    // Non-CP1251 + Cyrillic overlay path (e.g. "/tmp/.../путь_田中"): tests OS root prefix
    // registration end-to-end inside CLocatorAPI.
    const fs::path overlay = overlayBase.path() / "\xD0\xBF\xD1\x83\xD1\x82\xD1\x8C_\xE7\x94\xB0\xE4\xB8\xAD";
    const fs::path savesDir = overlay / "appdata" / "savedgames";
    const fs::path shotsDir = overlay / "appdata" / "screenshots";
    fs::create_directories(root.path() / "gamedata");
    fs::create_directories(savesDir);
    fs::create_directories(shotsDir);

    xr_test::WriteFile(root.path() / "fsgame.ltx", "$arch_dir$ = false| false| $fs_root$\r\n"
                                                   "$game_data$ = true| true| $fs_root$| gamedata\\\r\n"
                                                   "$app_data_root$ = false| false| $fs_root$| appdata\\\r\n"
                                                   "$game_saves$ = true| false| $app_data_root$| savedgames\\\r\n"
                                                   "$screenshots$ = true| false| $app_data_root$| screenshots\\\r\n"
                                                   "$downloads$ = false| false| $app_data_root$\r\n"
                                                   "$logs$ = true| false| $app_data_root$| logs\\\r\n");

    // Pre-existing UTF-8 NFD files on disk: "новыи\u0306.scop", "е\u0308жик.scop", "е\u0308жик_ex.scop".
    const std::string nfdNovyi = "\xD0\xBD\xD0\xBE\xD0\xB2\xD1\x8B\xD0\xB8\xCC\x86.scop";
    const std::string nfdEzhik = "\xD0\xB5\xCC\x88\xD0\xB6\xD0\xB8\xD0\xBA.scop";
    const std::string nfcEzhik = "\xD1\x91\xD0\xB6\xD0\xB8\xD0\xBA.scop";
    const std::string nfdEzhikEx = "\xD0\xB5\xCC\x88\xD0\xB6\xD0\xB8\xD0\xBA_ex.scop";
    const std::string nfcEzhikEx = "\xD1\x91\xD0\xB6\xD0\xB8\xD0\xBA_ex.scop";
    xr_test::WriteFile(savesDir / nfdNovyi, "nfd_novyi");
    xr_test::WriteFile(savesDir / nfdEzhik, "nfd_ezhik");
    xr_test::WriteFile(savesDir / nfdEzhikEx, "nfd_ezhik_ex_old");

    // Optional legacy raw-CP1251 file ("старый.scop"): Linux ext4/tmpfs accepts raw bytes;
    // macOS APFS may reject invalid UTF-8 with EILSEQ.
    const std::string rawLegacyName = "\xF1\xF2\xE0\xF0\xFB\xE9.scop";
    const std::string utf8LegacyName = "\xD1\x81\xD1\x82\xD0\xB0\xD1\x80\xD1\x8B\xD0\xB9.scop";
    bool hasLegacyRaw = false;
    {
        std::ofstream rawOut(savesDir / rawLegacyName, std::ios::binary);
        if (rawOut.good())
        {
            rawOut << "legacy_raw";
            rawOut.flush();
            hasLegacyRaw = rawOut.good() && HasDiskFile(savesDir, rawLegacyName);
        }
    }

    const std::string fsgame = (root.path() / "fsgame.ltx").string();
    const std::string params = "-overlaypath " + overlay.string();

    RegisterCoreHooks();
    Core.Initialize("vfs_encoding", params.c_str(), /*init_fs=*/true, fsgame.c_str());
    CHECK(xr_FS != nullptr);
    if (xr_FS)
    {
        // 1. Pre-existing NFD files appear as composed CP1251 in file_list and can be read/overwritten/renamed/deleted.
        const char* cpNovyi = "\xED\xEE\xE2\xFB\xE9.scop";
        const char* cpEzhik = "\xB8\xE6\xE8\xEA.scop";
        const char* cpEzhikEx = "\xB8\xE6\xE8\xEA_ex.scop";
        {
            FS_FileSet list;
            FS.file_list(list, "$game_saves$", FS_ListFiles);
            CHECK(list.find(FS_File(cpNovyi)) != list.end());
            CHECK(list.find(FS_File(cpEzhik)) != list.end());
            CHECK(list.find(FS_File(cpEzhikEx)) != list.end());
        }
        CHECK(FS.exist("$game_saves$", cpNovyi));
        CHECK(FS.exist("$game_saves$", cpEzhik));
        CHECK(FS.exist("$game_saves$", cpEzhikEx));
        CHECK_STR(ReadVfs("$game_saves$", cpNovyi), "nfd_novyi");
        CHECK_STR(ReadVfs("$game_saves$", cpEzhik), "nfd_ezhik");
        CHECK_STR(ReadVfs("$game_saves$", cpEzhikEx), "nfd_ezhik_ex_old");

        // Overwriting NFD overrides via w_open / w_open_ex unlinks the stale disk path,
        // clears m_disk_path_overrides, and updates m_files size/mtime for subsequent r_open.
        CHECK(WriteVfs("$game_saves$", cpEzhik, "overwritten_ezhik_nfc"));
        CHECK(!HasDiskFile(savesDir, nfdEzhik));
        CHECK(HasDiskFile(savesDir, nfcEzhik));
        CHECK_STR(ReadVfs("$game_saves$", cpEzhik), "overwritten_ezhik_nfc");
        {
            string_path ezhikFull;
            FS.update_path(ezhikFull, "$game_saves$", cpEzhik);
            CHECK(FS.file_length(ezhikFull) == 21);
        }

        CHECK(WriteVfsEx("$game_saves$", cpEzhikEx, "overwritten_ex"));
        CHECK(!HasDiskFile(savesDir, nfdEzhikEx));
        CHECK(HasDiskFile(savesDir, nfcEzhikEx));
        CHECK_STR(ReadVfs("$game_saves$", cpEzhikEx), "overwritten_ex");
        FS.file_delete("$game_saves$", cpEzhikEx);
        CHECK(!FS.exist("$game_saves$", cpEzhikEx));

        if (hasLegacyRaw)
        {
            CHECK(FS.exist("$game_saves$", rawLegacyName.c_str()));
            CHECK_STR(ReadVfs("$game_saves$", rawLegacyName.c_str()), "legacy_raw");
            CHECK(WriteVfs("$game_saves$", rawLegacyName.c_str(), "overwritten_legacy_nfc"));
            CHECK(!HasDiskFile(savesDir, rawLegacyName));
            CHECK(HasDiskFile(savesDir, utf8LegacyName));
            CHECK_STR(ReadVfs("$game_saves$", rawLegacyName.c_str()), "overwritten_legacy_nfc");
            FS.file_delete("$game_saves$", rawLegacyName.c_str());
            CHECK(!FS.exist("$game_saves$", rawLegacyName.c_str()));
            CHECK(!HasDiskFile(savesDir, rawLegacyName));
            CHECK(!HasDiskFile(savesDir, utf8LegacyName));
        }

        const char* cpRenamedNfd = "\xEF\xE5\xF0\xE5\xE8\xEC\xE5\xED\xEE\xE2\xE0\xED.scop"; // "переименован.scop"
        string_path nfdSrc, nfdDst;
        FS.update_path(nfdSrc, "$game_saves$", cpNovyi);
        FS.update_path(nfdDst, "$game_saves$", cpRenamedNfd);
        FS.file_rename(nfdSrc, nfdDst);
        CHECK(!FS.exist("$game_saves$", cpNovyi));
        CHECK(FS.exist("$game_saves$", cpRenamedNfd));
        CHECK_STR(ReadVfs("$game_saves$", cpRenamedNfd), "nfd_novyi");
        FS.file_delete("$game_saves$", cpRenamedNfd);
        FS.file_delete("$game_saves$", cpEzhik);
        CHECK(!FS.exist("$game_saves$", cpRenamedNfd));
        CHECK(!FS.exist("$game_saves$", cpEzhik));

        // 2. Write CP1251 save/screenshot names via FS.w_open -> verify NFC UTF-8 on disk.
        struct SaveCase
        {
            const char* cp1251;
            const char* nfcUtf8;
            const char* payload;
        };
        const SaveCase writes[] = {
            {"\xCF\xB8.scop", "\xD0\x9F\xD1\x91.scop", "save_pyo"},
            {"\xED\xEE\xE2\xFB\xE9.scop", "\xD0\xBD\xD0\xBE\xD0\xB2\xD1\x8B\xD0\xB9.scop", "save_novyi"},
            {"\xB8\xE6\xE8\xEA.scop", "\xD1\x91\xD0\xB6\xD0\xB8\xD0\xBA.scop", "save_ezhik"},
        };
        for (const auto& w : writes)
        {
            CHECK(WriteVfs("$game_saves$", w.cp1251, w.payload));
            CHECK(HasDiskFile(savesDir, w.nfcUtf8));
        }

        const char* cpShot = "\xF1\xEA\xF0\xE8\xED_\xF2\xE5\xF1\xF2.dds";
        const char* utf8Shot = "\xD1\x81\xD0\xBA\xD1\x80\xD0\xB8\xD0\xBD_\xD1\x82\xD0\xB5\xD1\x81\xD1\x82.dds";
        CHECK(WriteVfs("$screenshots$", cpShot, "dds_bytes"));
        CHECK(HasDiskFile(shotsDir, utf8Shot));
        CHECK(FS.exist("$screenshots$", cpShot));
        CHECK_STR(ReadVfs("$screenshots$", cpShot), "dds_bytes");

        // 3. Rescan + file_list + file_list_open return CP1251 names; exist/r_open succeed.
        FS_Path* savesPath = FS.get_path("$game_saves$");
        CHECK(savesPath != nullptr);
        if (savesPath)
            FS.rescan_path(savesPath->m_Path, false);

        FS_FileSet fileSet;
        FS.file_list(fileSet, "$game_saves$", FS_ListFiles);
        xr_vector<pstr>* rawList = FS.file_list_open("$game_saves$", "", FS_ListFiles);
        CHECK(rawList != nullptr);

        std::set<std::string> openedNames;
        if (rawList)
        {
            for (const pstr entry : *rawList)
                openedNames.emplace(entry);
            FS.file_list_close(rawList);
            CHECK(rawList == nullptr);
        }

        for (const auto& w : writes)
        {
            CHECK(fileSet.find(FS_File(w.cp1251)) != fileSet.end());
            CHECK(openedNames.count(w.cp1251) == 1u);
            CHECK(FS.exist("$game_saves$", w.cp1251));
            CHECK_STR(ReadVfs("$game_saves$", w.cp1251), w.payload);
        }

        // 4. Rename & delete CP1251 files through CLocatorAPI -> NFC UTF-8 on disk updated.
        const char* cpTyo = "\xD2\xB8.scop"; // "Тё.scop"
        const char* utf8Tyo = "\xD0\xA2\xD1\x91.scop";
        string_path srcPath, dstPath;
        FS.update_path(srcPath, "$game_saves$", writes[0].cp1251);
        FS.update_path(dstPath, "$game_saves$", cpTyo);
        FS.file_rename(srcPath, dstPath);

        CHECK(!FS.exist("$game_saves$", writes[0].cp1251));
        CHECK(!HasDiskFile(savesDir, writes[0].nfcUtf8));
        CHECK(FS.exist("$game_saves$", cpTyo));
        CHECK(HasDiskFile(savesDir, utf8Tyo));
        CHECK_STR(ReadVfs("$game_saves$", cpTyo), "save_pyo");

        FS.file_delete("$game_saves$", cpTyo);
        CHECK(!FS.exist("$game_saves$", cpTyo));
        CHECK(!HasDiskFile(savesDir, utf8Tyo));

        // 4b. Issue #148: FS_Path inserts missing separator between _Root and _Add
        // (regression: "\...\gamedata" + "fonts\" previously became "\...\gamedatafonts\").
        {
            FS_Path overlayPath("\\applications\\openxray.app\\contents\\resources\\gamedata", "fonts\\", "", "",
                                FS_Path::flRecurse);
            CHECK_STR(overlayPath.m_Path, "\\applications\\openxray.app\\contents\\resources\\gamedata\\fonts\\");
            CHECK_STR(overlayPath.m_Root, "\\applications\\openxray.app\\contents\\resources\\gamedata\\");

            FS_Path withSlash("\\applications\\openxray.app\\contents\\resources\\gamedata\\", "fonts\\", "", "",
                              FS_Path::flRecurse);
            CHECK_STR(withSlash.m_Path, "\\applications\\openxray.app\\contents\\resources\\gamedata\\fonts\\");
        }

        // 4c. Issue #148: UTF-8 Cyrillic lookup resolves a CP1251-registered file via FS.exist / FS.r_open.
        {
            const char* cpSaveName = "\xEF\xF0\xEE\xE1\xE0.dds";                       // "проба.dds" in CP1251
            const char* utf8SaveName = "\xD0\xBF\xD1\x80\xD0\xBE\xD0\xB1\xD0\xB0.dds"; // "проба.dds" in UTF-8
            CHECK(WriteVfs("$game_saves$", cpSaveName, "dds_thumb_payload"));
            CHECK(FS.exist("$game_saves$", cpSaveName));
            CHECK(FS.exist("$game_saves$", utf8SaveName));
            CHECK_STR(ReadVfs("$game_saves$", utf8SaveName), "dds_thumb_payload");
            FS.file_delete("$game_saves$", cpSaveName);
            CHECK(!FS.exist("$game_saves$", cpSaveName));
        }

        // 4d. Creating a new save with a UTF-8 Cyrillic filename normalizes to CP1251 internally
        // and writes clean single-encoded NFC UTF-8 on disk (no double-UTF-8 mojibake).
        {
            const char* utf8NewScop =
                "ragnar - \xD0\xBF\xD1\x80\xD0\xB8\xD0\xB1\xD1\x8B\xD1\x82\xD0\xB8\xD0\xB5 "
                "\xD0\xBD\xD0\xB0 "
                "\xC2\xAB\xD0\xA1\xD0\xBA\xD0\xB0\xD0\xB4\xD0\xBE\xD0\xB2\xD1\x81\xD0\xBA\xC2\xBB.scop";
            const char* utf8NewDds =
                "ragnar - \xD0\xBF\xD1\x80\xD0\xB8\xD0\xB1\xD1\x8B\xD1\x82\xD0\xB8\xD0\xB5 "
                "\xD0\xBD\xD0\xB0 \xC2\xAB\xD0\xA1\xD0\xBA\xD0\xB0\xD0\xB4\xD0\xBE\xD0\xB2\xD1\x81\xD0\xBA\xC2\xBB.dds";
            const char* cpNewScop =
                "ragnar - \xEF\xF0\xE8\xE1\xFB\xF2\xE8\xE5 \xED\xE0 \xAB\xD1\xEA\xE0\xE4\xEE\xE2\xF1\xEA\xBB.scop";
            CHECK(WriteVfs("$game_saves$", utf8NewScop, "scop_data"));
            CHECK(WriteVfs("$game_saves$", utf8NewDds, "dds_data"));
            CHECK(HasDiskFile(savesDir, utf8NewScop));
            CHECK(HasDiskFile(savesDir, utf8NewDds));
            CHECK(FS.exist("$game_saves$", utf8NewScop));
            CHECK(FS.exist("$game_saves$", cpNewScop));
            CHECK_STR(ReadVfs("$game_saves$", utf8NewScop), "scop_data");
            CHECK_STR(ReadVfs("$game_saves$", cpNewScop), "scop_data");
            FS.file_delete("$game_saves$", utf8NewScop);
            FS.file_delete("$game_saves$", utf8NewDds);
            CHECK(!HasDiskFile(savesDir, utf8NewScop));
            CHECK(!HasDiskFile(savesDir, utf8NewDds));
        }

        // 4e. Issue #175: CLocatorAPI::file_list resolves UTF-8 NFC/NFD/wildcard/comma masks against
        // CP1251-indexed saves (regression: ui_load_dialog.script passes CUILines::GetText() UTF-8).
        {
            const char* utf8YanovScop = "ragnar - \xD0\xBF\xD0\xB5\xD1\x80\xD0\xB5\xD1\x85\xD0\xBE\xD0\xB4 "
                                        "\xD1\x81 \xD0\x97\xD0\xB0\xD1\x82\xD0\xBE\xD0\xBD\xD0\xB0 "
                                        "\xD0\xBD\xD0\xB0 \xC2\xAB\xD0\xAF\xD0\xBD\xD0\xBE\xD0\xB2\xC2\xBB.scop";
            const char* utf8YanovDds = "ragnar - \xD0\xBF\xD0\xB5\xD1\x80\xD0\xB5\xD1\x85\xD0\xBE\xD0\xB4 "
                                       "\xD1\x81 \xD0\x97\xD0\xB0\xD1\x82\xD0\xBE\xD0\xBD\xD0\xB0 "
                                       "\xD0\xBD\xD0\xB0 \xC2\xAB\xD0\xAF\xD0\xBD\xD0\xBE\xD0\xB2\xC2\xBB.dds";
            const char* cpYanovScop = "ragnar - \xEF\xE5\xF0\xE5\xF5\xEE\xE4 \xF1 \xC7\xE0\xF2\xEE\xED\xE0 "
                                      "\xED\xE0 \xAB\xDF\xED\xEE\xE2\xBB.scop";
            const std::string nfdGlowScop = "ragnar - \xD0\xBD\xD0\xB0\xD0\xB8\xCC\x86\xD0\xB4\xD0\xB5\xD0\xBD "
                                            "\xD0\xB8\xD1\x81\xD1\x82\xD0\xBE\xD1\x87\xD0\xBD\xD0\xB8\xD0\xBA "
                                            "\xD1\x81\xD1\x82\xD1\x80\xD0\xB0\xD0\xBD\xD0\xBD\xD0\xBE\xD0\xB3\xD0\xBE "
                                            "\xD1\x81\xD0\xB2\xD0\xB5\xD1\x87\xD0\xB5\xD0\xBD\xD0\xB8\xD1\x8F.scop";
            const char* nfcGlowScop = "ragnar - \xD0\xBD\xD0\xB0\xD0\xB9\xD0\xB4\xD0\xB5\xD0\xBD "
                                      "\xD0\xB8\xD1\x81\xD1\x82\xD0\xBE\xD1\x87\xD0\xBD\xD0\xB8\xD0\xBA "
                                      "\xD1\x81\xD1\x82\xD1\x80\xD0\xB0\xD0\xBD\xD0\xBD\xD0\xBE\xD0\xB3\xD0\xBE "
                                      "\xD1\x81\xD0\xB2\xD0\xB5\xD1\x87\xD0\xB5\xD0\xBD\xD0\xB8\xD1\x8F.scop";
            const char* utf8CommaScop =
                "\xD0\xBF\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82, \xD0\x97\xD0\xBE\xD0\xBD\xD0\xB0.scop";
            const char* cpCommaScop = "\xEF\xF0\xE8\xE2\xE5\xF2, \xC7\xEE\xED\xE0.scop";

            CHECK(WriteVfs("$game_saves$", utf8YanovScop, "yanov_scop"));
            CHECK(WriteVfs("$game_saves$", utf8YanovDds, "yanov_dds"));
            CHECK(WriteVfs("$game_saves$", utf8CommaScop, "comma_scop"));
            xr_test::WriteFile(savesDir / nfdGlowScop, "glow_nfd_scop");
            if (savesPath)
                FS.rescan_path(savesPath->m_Path, false);

            // 1. Exact NFC UTF-8 mask (what CUILines::GetText() passes into ui_load_dialog.file_exist)
            {
                FS_FileSet matched;
                const size_t n = FS.file_list(matched, "$game_saves$", FS_ListFiles | FS_RootOnly, utf8YanovScop);
                CHECK_EQ(n, size_t{1});
                CHECK(matched.find(FS_File(cpYanovScop)) != matched.end());
            }
            {
                FS_FileSet matched;
                const size_t n = FS.file_list(matched, "$game_saves$", FS_ListFiles | FS_RootOnly, utf8YanovDds);
                CHECK_EQ(n, size_t{1});
            }
            // 2. Exact NFD & NFC UTF-8 masks against a pre-existing APFS NFD save
            {
                FS_FileSet matched_nfd;
                CHECK_EQ(FS.file_list(matched_nfd, "$game_saves$", FS_ListFiles | FS_RootOnly, nfdGlowScop.c_str()),
                         size_t{1});
                FS_FileSet matched_nfc;
                CHECK_EQ(FS.file_list(matched_nfc, "$game_saves$", FS_ListFiles | FS_RootOnly, nfcGlowScop), size_t{1});
            }
            // 3. UTF-8 wildcards (single & comma-separated sequence)
            {
                FS_FileSet matched;
                const size_t n = FS.file_list(matched, "$game_saves$", FS_ListFiles | FS_RootOnly,
                                              "*\xC2\xAB\xD0\xAF\xD0\xBD\xD0\xBE\xD0\xB2\xC2\xBB.scop");
                CHECK_EQ(n, size_t{1});
            }
            {
                FS_FileSet matched;
                const size_t n = FS.file_list(matched, "$game_saves$", FS_ListFiles | FS_RootOnly,
                                              "*\xD0\x97\xD0\xB0\xD1\x82\xD0\xBE\xD0\xBD\xD0\xB0*.scop,*"
                                              "\xD1\x81\xD0\xB2\xD0\xB5\xD1\x87\xD0\xB5\xD0\xBD\xD0\xB8\xD1\x8F*.scop");
                CHECK_EQ(n, size_t{2});
            }
            // 4. CP1251 exact mask
            {
                FS_FileSet matched;
                const size_t n = FS.file_list(matched, "$game_saves$", FS_ListFiles | FS_RootOnly, cpYanovScop);
                CHECK_EQ(n, size_t{1});
            }
            // 5. Filename containing a comma (no wildcards): must not false-match fragment siblings
            {
                const char* utf8ZoneScop = "\xD0\x97\xD0\xBE\xD0\xBD\xD0\xB0.scop"; // "Зона.scop"
                CHECK(WriteVfs("$game_saves$", utf8ZoneScop, "zone_only_scop"));
                FS_FileSet matched_utf8;
                CHECK_EQ(FS.file_list(matched_utf8, "$game_saves$", FS_ListFiles | FS_RootOnly, utf8CommaScop),
                         size_t{1});
                CHECK(matched_utf8.find(FS_File(cpCommaScop)) != matched_utf8.end());
                FS_FileSet matched_cp;
                CHECK_EQ(FS.file_list(matched_cp, "$game_saves$", FS_ListFiles | FS_RootOnly, cpCommaScop), size_t{1});

                // After deleting "привет, Зона.scop", sibling "Зона.scop" must NOT false-match.
                FS.file_delete("$game_saves$", utf8CommaScop);
                FS_FileSet matched_after_del;
                CHECK_EQ(FS.file_list(matched_after_del, "$game_saves$", FS_ListFiles | FS_RootOnly, utf8CommaScop),
                         size_t{0});
                FS.file_delete("$game_saves$", utf8ZoneScop);
                CHECK(!FS.exist("$game_saves$", utf8ZoneScop));
            }
            // 6. Two-pass precedence: exact CP1251 match takes priority over UTF-8 fallback ("Рё" vs "и")
            {
                const char* utf8RyoScop = "\xD0\xA0\xD1\x91.scop"; // UTF-8 "Рё.scop" -> CP1251 "\xD0\xB8.scop"
                const char* cpRyoScop = "\xD0\xB8.scop";           // CP1251 "Рё.scop" (same bytes as UTF-8 "и.scop")
                const char* utf8IScop = "\xD0\xB8.scop";           // UTF-8 "и.scop" -> CP1251 "\xE8.scop"
                const char* cpIScop = "\xE8.scop";                 // CP1251 "и.scop"
                xr_test::WriteFile(savesDir / utf8RyoScop, "ryo_scop");
                xr_test::WriteFile(savesDir / utf8IScop, "i_scop");
                if (savesPath)
                    FS.rescan_path(savesPath->m_Path, false);

                // Pass 1 hits CP1251 "Рё.scop" directly; must NOT union-match "и.scop".
                FS_FileSet matched_pass1;
                CHECK_EQ(FS.file_list(matched_pass1, "$game_saves$", FS_ListFiles | FS_RootOnly, cpRyoScop), size_t{1});
                CHECK(matched_pass1.find(FS_File(cpRyoScop)) != matched_pass1.end());
                CHECK(matched_pass1.find(FS_File(cpIScop)) == matched_pass1.end());

                // Once "Рё.scop" is gone, Pass 2 falls back UTF-8 "\xD0\xB8.scop" -> CP1251 "\xE8.scop" ("и.scop").
                std::error_code ec;
                fs::remove(savesDir / utf8RyoScop, ec);
                if (savesPath)
                    FS.rescan_path(savesPath->m_Path, false);
                FS_FileSet matched_pass2;
                CHECK_EQ(FS.file_list(matched_pass2, "$game_saves$", FS_ListFiles | FS_RootOnly, utf8IScop), size_t{1});
                CHECK(matched_pass2.find(FS_File(cpIScop)) != matched_pass2.end());

                FS.file_delete("$game_saves$", cpIScop);
                CHECK(!FS.exist("$game_saves$", cpIScop));
            }

            FS.file_delete("$game_saves$", utf8YanovScop);
            FS.file_delete("$game_saves$", utf8YanovDds);
            FS.file_delete("$game_saves$", nfcGlowScop);
            CHECK(!FS.exist("$game_saves$", utf8YanovScop));
            CHECK(!FS.exist("$game_saves$", utf8YanovDds));
            CHECK(!FS.exist("$game_saves$", nfcGlowScop));
            CHECK(!FS.exist("$game_saves$", utf8CommaScop));
        }

        // 5. CreateLog + RotateLogs under non-CP1251 `$logs$` (-overlaypath) and OS UTF-8 SetLogDirectory().
        const std::string userUtf8 = S(Cp1251ToUtf8(Core.UserName));
        const std::string logBase = "vfs_encoding_" + userUtf8;
        {
            CloseLog();
            const fs::path logsDir = overlay / "logs";
            fs::create_directories(logsDir);
            xr_test::WriteFile(logsDir / (logBase + ".log"), "overlay_prev_0");
            xr_test::WriteFile(logsDir / (logBase + ".log.1"), "overlay_prev_1");

            CreateLog(false);
            CHECK_STR(xr_test::ReadFile(logsDir / (logBase + ".log.1")), "overlay_prev_0");
            CHECK_STR(xr_test::ReadFile(logsDir / (logBase + ".log.2")), "overlay_prev_1");
            Msg("overlay_log_probe");
            FlushLog();
            CHECK(xr_test::ReadFile(logsDir / (logBase + ".log")).find("overlay_log_probe") != std::string::npos);
            CloseLog();
        }
        {
            const fs::path customLogsDir =
                overlayBase.path() / "\xD0\xBB\xD0\xBE\xD0\xB3\xD0\xB8_\xE7\x94\xB0\xE4\xB8\xAD";
            fs::create_directories(customLogsDir);
            xr_test::WriteFile(customLogsDir / (logBase + ".log"), "custom_prev_0");
            xr_test::WriteFile(customLogsDir / (logBase + ".log.1"), "custom_prev_1");

            SetLogDirectory(customLogsDir.string().c_str());
            CreateLog(false);
            CHECK_STR(xr_test::ReadFile(customLogsDir / (logBase + ".log.1")), "custom_prev_0");
            CHECK_STR(xr_test::ReadFile(customLogsDir / (logBase + ".log.2")), "custom_prev_1");
            Msg("custom_dir_log_probe");
            FlushLog();
            CHECK(xr_test::ReadFile(customLogsDir / (logBase + ".log")).find("custom_dir_log_probe") !=
                  std::string::npos);
            CloseLog();
            SetLogDirectory(nullptr);
        }
    }
    Core._destroy();

    CHECK(xr_FS == nullptr);
    CHECK(xr_EFS == nullptr);
    ClearOsRootPrefixes();
}
} // namespace

int main()
{
    test_pure_ascii_and_separators();
    test_pure_cp1251_roundtrip_and_no_false_positive();
    test_pure_nfd_folding_and_decomposition();
    test_pure_os_prefix_and_invalid_utf8();
    test_locator_utf8_roundtrips();

    return xr_test::finish("vfs_encoding");
}
