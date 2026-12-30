// CTest `vfs_hardening` (M2.3 #25): regression net for the L0 `vfs` of M2.2 #24.
//  - ResolveGameData: fsgame.ltx precedence (Cli > Env > Cwd > AppBundleSibling > HomeGames >
//    Applications > PrefDir) and shader overlay priority / dedup, all through a fake `exists`
//  - ResolveConfigSavePath / AtomicWriteFile (#47, `cfg_save`)
//  - CInifile parsing, `[child]:parent` inheritance, write + save/load roundtrip
//  - CLocatorAPI on a scratch tree: `.db` / `.xdb` archive lookup next to loose files, and
//    `-overlaypath` rebasing of `$app_data_root$` children (`$game_saves$`, `$screenshots$`,
//    `$downloads$`); Core + FS are torn down completely so LSan sees no leak

#include "common/temp_dir.hpp"
#include "common/xr_test.hpp"

#include "vfs/vfs.h"
#include "vfs/stream_reader.h"
#include "core/Compression/rt_compressor.h"
#include "core/VfsHooks.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using namespace xray::vfs;
using xr_test::ReadFile;
using xr_test::TempDir;
using xr_test::WriteFile;

namespace
{
std::string S(const xr_string& s)
{
    return std::string(s.data(), s.size());
}

// =============================================================================================
// ResolveGameData

// In-memory file system for GameDataQuery::exists: answers from a set, records every probe.
struct FakeFs
{
    std::set<std::string> present;
    std::vector<std::string> probes;

    std::function<bool(pcstr)> probe()
    {
        return [this](pcstr path)
        {
            probes.emplace_back(path);
            return present.count(path) != 0;
        };
    }
    size_t probe_count(const std::string& path) const
    {
        return static_cast<size_t>(std::count(probes.begin(), probes.end(), path));
    }
};

constexpr pcstr kCwd = "/work";
constexpr pcstr kExeDir = "/opt/xr/bin";
constexpr pcstr kHome = "/home/u";
constexpr pcstr kPref = "/home/u/.local/share/GSC/CoP/";
constexpr pcstr kInstall = "/usr/share";

constexpr pcstr kCwdLtx = "/work/fsgame.ltx";
constexpr pcstr kHomeGamesLtx = "/home/u/Games/STALKER-CoP/fsgame.ltx";
constexpr pcstr kApplicationsLtx = "/Applications/STALKER-CoP/fsgame.ltx";
constexpr pcstr kHomeApplicationsLtx = "/home/u/Applications/STALKER-CoP/fsgame.ltx";
constexpr pcstr kBundleSiblingLtx = "/Volumes/G/STALKER-CoP/fsgame.ltx";

GameDataQuery BaseQuery(FakeFs& ffs)
{
    GameDataQuery q;
    q.cwd = kCwd;
    q.exe_dir = kExeDir;
    q.home_dir = kHome;
    q.pref_dir = kPref;
    q.install_dataroot_dir = kInstall;
    q.exists = ffs.probe();
    return q;
}

void test_join_and_parent_helpers()
{
    CHECK_STR(S(JoinPath("a", "b")), "a/b");
    CHECK_STR(S(JoinPath("a/", "b")), "a/b");
    CHECK_STR(S(JoinPath("a/", "/b")), "a/b");
    CHECK_STR(S(JoinPath("", "b")), "b");
    CHECK_STR(S(JoinPath(nullptr, "b")), "b");
    CHECK_STR(S(JoinPath("a", "")), "a");
    CHECK_STR(S(JoinPath("a", nullptr)), "a");

    CHECK_STR(S(ParentDir("a/b/c")), "a/b");
    CHECK_STR(S(ParentDir("a/b/c/")), "a/b");
    CHECK_STR(S(ParentDir("c")), "");
    CHECK_STR(S(ParentDir("/c")), "/");
    CHECK_STR(S(ParentDir("/")), "/");
    CHECK_STR(S(ParentDir(nullptr)), "");
}

void test_resolve_cli_wins_without_probe()
{
    FakeFs ffs;
    ffs.present = {kCwdLtx, kHomeGamesLtx, kApplicationsLtx};
    GameDataQuery q = BaseQuery(ffs);
    q.cli_fsltx = "/games/cop/fsgame.ltx"; // does not exist: explicit, the caller reports a miss
    q.env_fsltx = "/env/fsgame.ltx";
    const GameDataPaths r = ResolveGameData(q);
    CHECK(r.source == GameDataSource::Cli);
    CHECK_STR(S(r.fsgame_ltx), "/games/cop/fsgame.ltx");
    CHECK_STR(S(r.game_root), "/games/cop");
    CHECK_STR(S(r.appdata_root), kPref);
    CHECK(ffs.probe_count("/games/cop/fsgame.ltx") == 0);
    CHECK(ffs.probe_count(kCwdLtx) == 0); // no candidate scan once -fsltx is given

    // Relative -fsltx: game_root "" = relative to the CWD.
    q.cli_fsltx = "fsgame.ltx";
    CHECK_STR(S(ResolveGameData(q).game_root), "");
}

void test_resolve_env_beats_cwd()
{
    FakeFs ffs;
    ffs.present = {kCwdLtx};
    GameDataQuery q = BaseQuery(ffs);
    q.cli_fsltx = ""; // empty -fsltx value is ignored
    q.env_fsltx = "/env/cop/fsgame.ltx";
    const GameDataPaths r = ResolveGameData(q);
    CHECK(r.source == GameDataSource::Env);
    CHECK_STR(S(r.fsgame_ltx), "/env/cop/fsgame.ltx");
    CHECK_STR(S(r.game_root), "/env/cop");

    q.env_fsltx = ""; // empty env var falls through to the scan
    CHECK(ResolveGameData(q).source == GameDataSource::Cwd);
}

void test_resolve_cwd_beats_everything_below()
{
    FakeFs ffs;
    ffs.present = {kCwdLtx, kBundleSiblingLtx, kHomeGamesLtx, kApplicationsLtx, kHomeApplicationsLtx};
    GameDataQuery q = BaseQuery(ffs);
    q.exe_dir = "/Volumes/G/OpenXRay.app/Contents/MacOS";
    const GameDataPaths r = ResolveGameData(q);
    CHECK(r.source == GameDataSource::Cwd);
    CHECK_STR(S(r.fsgame_ltx), kCwdLtx);
    CHECK_STR(S(r.game_root), kCwd);
}

void test_resolve_app_bundle_sibling()
{
    // SDL_GetBasePath() returns Contents/Resources/ for bundled apps, the binary sits in MacOS/.
    const char* const exe_dirs[] = {
        "/Volumes/G/OpenXRay.app/Contents/MacOS",
        "/Volumes/G/OpenXRay.app/Contents/MacOS/",
        "/Volumes/G/OpenXRay.app/Contents/Resources",
        "/Volumes/G/OpenXRay.app/Contents/Resources/",
    };
    for (const char* exe_dir : exe_dirs)
    {
        FakeFs ffs;
        ffs.present = {kBundleSiblingLtx, kHomeGamesLtx, kApplicationsLtx};
        GameDataQuery q = BaseQuery(ffs);
        q.cwd = "/"; // Finder launches with CWD "/": no fsgame.ltx there
        q.exe_dir = exe_dir;
        const GameDataPaths r = ResolveGameData(q);
        if (r.source != GameDataSource::AppBundleSibling)
            std::cerr << "  exe_dir " << exe_dir << " -> source " << static_cast<int>(r.source) << "\n";
        CHECK(r.source == GameDataSource::AppBundleSibling);
        CHECK_STR(S(r.fsgame_ltx), kBundleSiblingLtx);
        CHECK_STR(S(r.game_root), "/Volumes/G/STALKER-CoP");
    }

    // Look-alikes that are not a bundle: no `.app` parent, or the wrong Contents child.
    for (const char* exe_dir : {"/opt/Contents/MacOS", "/Volumes/G/OpenXRay.app/Contents/Frameworks",
                                "/Volumes/G/OpenXRay.app/MacOS", "/Volumes/G/OpenXRay.apps/Contents/MacOS"})
    {
        FakeFs ffs;
        ffs.present = {kBundleSiblingLtx, kHomeGamesLtx};
        GameDataQuery q = BaseQuery(ffs);
        q.exe_dir = exe_dir;
        const GameDataPaths r = ResolveGameData(q);
        if (r.source != GameDataSource::HomeGames)
            std::cerr << "  non-bundle exe_dir " << exe_dir << " -> source " << static_cast<int>(r.source) << "\n";
        CHECK(r.source == GameDataSource::HomeGames);
    }
}

void test_resolve_home_games_then_applications()
{
    {
        FakeFs ffs;
        ffs.present = {kHomeGamesLtx, kApplicationsLtx, kHomeApplicationsLtx};
        const GameDataPaths r = ResolveGameData(BaseQuery(ffs));
        CHECK(r.source == GameDataSource::HomeGames);
        CHECK_STR(S(r.fsgame_ltx), kHomeGamesLtx);
        CHECK_STR(S(r.game_root), "/home/u/Games/STALKER-CoP");
    }
    {
        FakeFs ffs;
        ffs.present = {kApplicationsLtx, kHomeApplicationsLtx};
        const GameDataPaths r = ResolveGameData(BaseQuery(ffs));
        CHECK(r.source == GameDataSource::Applications);
        CHECK_STR(S(r.fsgame_ltx), kApplicationsLtx); // system /Applications before ~/Applications
    }
    {
        FakeFs ffs;
        ffs.present = {kHomeApplicationsLtx};
        const GameDataPaths r = ResolveGameData(BaseQuery(ffs));
        CHECK(r.source == GameDataSource::Applications);
        CHECK_STR(S(r.fsgame_ltx), kHomeApplicationsLtx);
        CHECK_STR(S(r.game_root), "/home/u/Applications/STALKER-CoP");
    }
    {
        // No $HOME: /Applications is still probed, the home-based candidates are not.
        FakeFs ffs;
        ffs.present = {kHomeGamesLtx, kApplicationsLtx};
        GameDataQuery q = BaseQuery(ffs);
        q.home_dir = nullptr;
        CHECK(ResolveGameData(q).source == GameDataSource::Applications);
        CHECK(ffs.probe_count(kHomeGamesLtx) == 0);
    }
}

void test_resolve_pref_dir_fallback_and_probe_order()
{
    FakeFs ffs;
    GameDataQuery q = BaseQuery(ffs);
    q.exe_dir = "/Volumes/G/OpenXRay.app/Contents/MacOS";
    const GameDataPaths r = ResolveGameData(q);
    CHECK(r.source == GameDataSource::PrefDir);
    CHECK_STR(S(r.fsgame_ltx), "/home/u/.local/share/GSC/CoP/fsgame.ltx");
    CHECK_STR(S(r.game_root), "/home/u/.local/share/GSC/CoP");
    CHECK_STR(S(r.appdata_root), kPref);
    CHECK_STR(S(r.shader_overlay_dir), "");

    // Candidate order is the precedence order; each candidate is probed exactly once.
    const std::vector<std::string> expected = {kCwdLtx, kBundleSiblingLtx, kHomeGamesLtx, kApplicationsLtx,
                                               kHomeApplicationsLtx};
    CHECK(ffs.probes.size() >= expected.size());
    for (size_t i = 0; i < expected.size() && i < ffs.probes.size(); ++i)
        CHECK_STR(ffs.probes[i], expected[i]);
    for (const std::string& path : expected)
        CHECK(ffs.probe_count(path) == 1);

    // pref_dir unknown (resolved lazily by CLocatorAPI): empty path, empty root.
    FakeFs none;
    GameDataQuery lazy = BaseQuery(none);
    lazy.pref_dir = nullptr;
    const GameDataPaths l = ResolveGameData(lazy);
    CHECK(l.source == GameDataSource::PrefDir);
    CHECK_STR(S(l.fsgame_ltx), "");
    CHECK_STR(S(l.game_root), "");
    CHECK_STR(S(l.appdata_root), "");

    // No `exists` probe at all: nothing exists.
    GameDataQuery blind;
    blind.cwd = kCwd;
    blind.pref_dir = kPref;
    CHECK(ResolveGameData(blind).source == GameDataSource::PrefDir);

    // Empty query: no crash, PrefDir with empty paths.
    const GameDataPaths e = ResolveGameData(GameDataQuery{});
    CHECK(e.source == GameDataSource::PrefDir);
    CHECK_STR(S(e.fsgame_ltx), "");
}

void test_shader_overlay_priority()
{
    const std::string bin_overlay = "/opt/xr/bin/gamedata";
    const std::string cwd_overlay = "/work/res/gamedata";
    const std::string install_overlay = "/usr/share/openxray/gamedata";
    const auto gpu = [](const std::string& dir) { return dir + "/shaders/gpu"; };

    {
        // exe dir > CWD source tree > install prefix.
        FakeFs ffs;
        ffs.present = {kCwdLtx, gpu(bin_overlay), gpu(cwd_overlay), gpu(install_overlay)};
        CHECK_STR(S(ResolveGameData(BaseQuery(ffs)).shader_overlay_dir), bin_overlay);
    }
    {
        FakeFs ffs;
        ffs.present = {gpu(cwd_overlay), gpu(install_overlay)};
        CHECK_STR(S(ResolveGameData(BaseQuery(ffs)).shader_overlay_dir), cwd_overlay);
    }
    {
        FakeFs ffs;
        ffs.present = {gpu(install_overlay)};
        CHECK_STR(S(ResolveGameData(BaseQuery(ffs)).shader_overlay_dir), install_overlay);
    }
    {
        // A `gamedata` dir without shaders/gpu is not an overlay.
        FakeFs ffs;
        ffs.present = {bin_overlay, cwd_overlay + "/shaders"};
        CHECK_STR(S(ResolveGameData(BaseQuery(ffs)).shader_overlay_dir), "");
    }
    {
        // Trailing '/' on exe_dir does not leak into the overlay path.
        FakeFs ffs;
        ffs.present = {gpu(bin_overlay)};
        GameDataQuery q = BaseQuery(ffs);
        q.exe_dir = "/opt/xr/bin/";
        CHECK_STR(S(ResolveGameData(q).shader_overlay_dir), bin_overlay);
    }
}

void test_shader_overlay_bundle_dedup()
{
    const std::string resources = "/Volumes/G/OpenXRay.app/Contents/Resources/gamedata";
    const std::string macos = "/Volumes/G/OpenXRay.app/Contents/MacOS/gamedata";
    const auto gpu = [](const std::string& dir) { return dir + "/shaders/gpu"; };

    {
        // exe_dir == Contents/Resources: the bundle overlay and the exe-dir overlay are the same
        // directory; it must be probed once, not twice.
        FakeFs ffs;
        GameDataQuery q = BaseQuery(ffs);
        q.exe_dir = "/Volumes/G/OpenXRay.app/Contents/Resources/";
        const GameDataPaths r = ResolveGameData(q);
        CHECK_STR(S(r.shader_overlay_dir), "");
        CHECK(ffs.probe_count(gpu(resources)) == 1);
        CHECK(ffs.probe_count(gpu("/work/res/gamedata")) == 1);
        CHECK(ffs.probe_count(gpu("/usr/share/openxray/gamedata")) == 1);
    }
    {
        // exe_dir == Contents/MacOS: Contents/Resources/gamedata (bundle) beats MacOS/gamedata.
        FakeFs ffs;
        ffs.present = {gpu(resources), gpu(macos), gpu("/work/res/gamedata")};
        GameDataQuery q = BaseQuery(ffs);
        q.exe_dir = "/Volumes/G/OpenXRay.app/Contents/MacOS";
        CHECK_STR(S(ResolveGameData(q).shader_overlay_dir), resources);

        FakeFs only_macos;
        only_macos.present = {gpu(macos), gpu("/work/res/gamedata")};
        GameDataQuery q2 = BaseQuery(only_macos);
        q2.exe_dir = "/Volumes/G/OpenXRay.app/Contents/MacOS/";
        CHECK_STR(S(ResolveGameData(q2).shader_overlay_dir), macos);
    }
    {
        // Overlay search is independent from where fsgame.ltx came from (-fsltx here).
        FakeFs ffs;
        ffs.present = {gpu(resources)};
        GameDataQuery q = BaseQuery(ffs);
        q.cli_fsltx = "/games/cop/fsgame.ltx";
        q.exe_dir = "/Volumes/G/OpenXRay.app/Contents/Resources";
        const GameDataPaths r = ResolveGameData(q);
        CHECK(r.source == GameDataSource::Cli);
        CHECK_STR(S(r.shader_overlay_dir), resources);
    }
}

// =============================================================================================
// ResolveConfigSavePath (#47)

// Returns the resolved name, or "<rejected>" (and checks that `out` was cleared).
std::string Resolve(pcstr args, pcstr defaultConfigFile)
{
    string_path out;
    std::memset(out, 'X', sizeof(out));
    if (!ResolveConfigSavePath(args, defaultConfigFile, out))
    {
        CHECK(out[0] == '\0');
        return "<rejected>";
    }
    return out;
}

void test_config_save_path_accepts()
{
    CHECK_STR(Resolve("user", "default.ltx"), "user.ltx");
    CHECK_STR(Resolve("  user \t", "default.ltx"), "user.ltx");  // trimmed
    CHECK_STR(Resolve("user.ltx", "default.ltx"), "user.ltx");   // no ".ltx.ltx"
    CHECK_STR(Resolve("user.cfg", "default.ltx"), "user.ltx");   // extension replaced
    CHECK_STR(Resolve("a.b.c", "default.ltx"), "a.b.ltx");       // only the last extension
    CHECK_STR(Resolve(" my cfg ", "default.ltx"), "my cfg.ltx"); // inner space kept

    // Empty / whitespace args: fall back to the current config file (also trimmed).
    CHECK_STR(Resolve("", "user.ltx"), "user.ltx");
    CHECK_STR(Resolve(nullptr, "user.ltx"), "user.ltx");
    CHECK_STR(Resolve(" \t\r\n", "  cfg/user.ltx "), "cfg/user.ltx");

    // A '.' in a directory name is not an extension.
    CHECK_STR(Resolve("dir.v2/name", "x.ltx"), "dir.v2/name.ltx");
    CHECK_STR(Resolve("dir.v2/name.cfg", "x.ltx"), "dir.v2/name.ltx");
    CHECK_STR(Resolve("dir.v2\\name", "x.ltx"), "dir.v2\\name.ltx");
    CHECK_STR(Resolve("/abs/dir.d/user", "x.ltx"), "/abs/dir.d/user.ltx");
    CHECK_STR(Resolve("a..b/c", "x.ltx"), "a..b/c.ltx"); // ".." inside a name is not a component

    // Longest name that still fits string_path (with its terminator).
    const std::string fits(sizeof(string_path) - 1 - 4, 'a');
    CHECK_STR(Resolve(fits.c_str(), "x.ltx"), fits + ".ltx");
}

void test_config_save_path_rejects()
{
    for (const char* bad : {".ltx", "dir/", "dir\\", "dir/.ltx", "..", "../x", "..\\x", "a/../b", "a\\..\\b", "dir/..",
                            "  ../user  ", "../../etc/passwd"})
    {
        const std::string got = Resolve(bad, "default.ltx");
        if (got != "<rejected>")
            std::cerr << "  accepted \"" << bad << "\" as \"" << got << "\"\n";
        CHECK_STR(got, "<rejected>");
    }

    // Empty args and an unusable default.
    CHECK_STR(Resolve("", ""), "<rejected>");
    CHECK_STR(Resolve("   ", "   "), "<rejected>");
    CHECK_STR(Resolve(nullptr, nullptr), "<rejected>");
    CHECK_STR(Resolve("", ".ltx"), "<rejected>");
    CHECK_STR(Resolve(" ", "../user.ltx"), "<rejected>");

    // One byte too long for string_path.
    const std::string too_long(sizeof(string_path) - 4, 'a');
    CHECK_STR(Resolve(too_long.c_str(), "x.ltx"), "<rejected>");
}

// =============================================================================================
// AtomicWriteFile (#47)

size_t CountTmp(const fs::path& dir)
{
    size_t n = 0;
    std::error_code ec;
    for (const auto& entry : fs::recursive_directory_iterator(dir, ec))
    {
        if (entry.path().extension() == ".tmp" && entry.is_regular_file())
            ++n;
    }
    return n;
}

void test_atomic_write_replace()
{
    TempDir tmp("atomic");
    CHECK(tmp.ok());
    if (!tmp.ok())
        return;
    const fs::path target = tmp.path() / "user.ltx";
    const std::string target_s = target.string();

    const std::string first = "[section]\nkey = 1\n";
    CHECK(AtomicWriteFile(target_s.c_str(), first.data(), first.size()));
    CHECK_STR(ReadFile(target), first);
    CHECK(CountTmp(tmp.path()) == 0);

    const std::string second = "[section]\nkey = 2\nmore = yes\n";
    CHECK(AtomicWriteFile(target_s.c_str(), second.data(), second.size()));
    CHECK_STR(ReadFile(target), second); // replaced, not appended
    CHECK(CountTmp(tmp.path()) == 0);

    // Zero bytes: valid, truncates the target; data may be null.
    CHECK(AtomicWriteFile(target_s.c_str(), nullptr, 0));
    CHECK(fs::exists(target));
    CHECK(fs::file_size(target) == 0u);

    // Binary payload with embedded NULs survives byte-exact.
    const std::string bin("a\0b\xFF\r\n", 6);
    CHECK(AtomicWriteFile(target_s.c_str(), bin.data(), bin.size()));
    CHECK_STR(ReadFile(target), bin);

    size_t files = 0;
    for (const auto& entry : fs::directory_iterator(tmp.path()))
    {
        (void)entry;
        ++files;
    }
    CHECK(files == 1u); // only the target, no leftovers
}

void test_atomic_write_failures_keep_target()
{
    TempDir tmp("atomic_fail");
    CHECK(tmp.ok());
    if (!tmp.ok())
        return;
    const fs::path target = tmp.path() / "user.ltx";
    const std::string target_s = target.string();
    WriteFile(target, "original");
    const std::string payload = "new contents";

    // Bad arguments.
    CHECK(!AtomicWriteFile(nullptr, payload.data(), payload.size()));
    CHECK(!AtomicWriteFile("", payload.data(), payload.size()));
    CHECK(!AtomicWriteFile(target_s.c_str(), nullptr, 4));
    CHECK_STR(ReadFile(target), "original");

    // Missing parent directory: fails, does not create the directory, leaves no .tmp.
    const fs::path missing = tmp.path() / "no_such_dir" / "user.ltx";
    CHECK(!AtomicWriteFile(missing.string().c_str(), payload.data(), payload.size()));
    CHECK(!fs::exists(missing.parent_path()));
    CHECK(CountTmp(tmp.path()) == 0);

    // The .tmp cannot be created (a directory squats its name): target untouched.
    const fs::path squatter = tmp.path() / "user.ltx.tmp";
    fs::create_directory(squatter);
    CHECK(!AtomicWriteFile(target_s.c_str(), payload.data(), payload.size()));
    CHECK_STR(ReadFile(target), "original");
    CHECK(fs::is_directory(squatter)); // not ours to delete
    fs::remove(squatter);

    // rename() fails (target is a non-empty directory): the written .tmp is removed again.
    const fs::path dir_target = tmp.path() / "cfg_dir";
    fs::create_directory(dir_target);
    WriteFile(dir_target / "keep.txt", "keep");
    CHECK(!AtomicWriteFile(dir_target.string().c_str(), payload.data(), payload.size()));
    CHECK(fs::is_directory(dir_target));
    CHECK_STR(ReadFile(dir_target / "keep.txt"), "keep");
    CHECK(!fs::exists(tmp.path() / "cfg_dir.tmp"));
    CHECK(CountTmp(tmp.path()) == 0);
    CHECK_STR(ReadFile(target), "original");
}

// =============================================================================================
// CInifile

constexpr const char kIni[] = "; leading comment\r\n"
                              "[base]\r\n"
                              "name = base_name ; trailing comment\r\n"
                              "count = 42\r\n"
                              "pos = 1.5, -2, 3.25\r\n"
                              "flag = true\r\n"
                              "quoted = \"hello world\"\r\n"
                              "\r\n"
                              "[delta]\r\n"
                              "count = 99\r\n"
                              "d_only = 1\r\n"
                              "\r\n"
                              "[child]:base\r\n"
                              "name = child_name\r\n"
                              "extra = 7\r\n"
                              "\r\n"
                              "[gamma]:base, delta\r\n"
                              "\r\n"
                              "[MiXeD]\r\n"
                              "Key = v\r\n";

struct IniFromText
{
    std::string text;
    IReader reader;
    CInifile ini;

    explicit IniFromText(const char* src) : text(src), reader(text.data(), text.size()), ini(&reader) {}
};

void CheckParsedIni(const CInifile& ini)
{
    CHECK(ini.section_exist("base"));
    CHECK(ini.section_exist("child"));
    CHECK(ini.section_exist("gamma"));
    CHECK(ini.section_exist("mixed")); // section names are lower-cased
    CHECK(!ini.section_exist("missing"));

    CHECK_STR(ini.r_string("base", "name"), "base_name"); // comment and spaces stripped
    CHECK(ini.r_u32("base", "count") == 42u);
    const Fvector3 pos = ini.r_fvector3("base", "pos");
    CHECK_NEAR(pos.x, 1.5, 1e-6);
    CHECK_NEAR(pos.y, -2.0, 1e-6);
    CHECK_NEAR(pos.z, 3.25, 1e-6);
    CHECK(ini.r_bool("base", "flag"));
    CHECK_STR(ini.r_string("base", "quoted"), "\"hello world\""); // r_string leaves quotes
    CHECK_STR(ini.r_string_wb("base", "quoted").c_str(), "hello world");

    // `[child]:base`: inherits everything, overrides `name`, adds `extra`.
    CHECK_STR(ini.r_string("child", "name"), "child_name");
    CHECK(ini.r_u32("child", "count") == 42u);
    const Fvector3 cpos = ini.r_fvector3("child", "pos");
    CHECK_NEAR(cpos.z, 3.25, 1e-6);
    CHECK(ini.r_u32("child", "extra") == 7u);
    CHECK(ini.line_exist("child", "extra"));
    CHECK(!ini.line_exist("base", "extra")); // the parent is not modified
    CHECK(ini.line_count("base") == 5u);
    CHECK(ini.line_count("child") == 6u);

    // Multiple parents: applied left to right, later parents override earlier ones.
    CHECK(ini.r_u32("gamma", "count") == 99u);
    CHECK_STR(ini.r_string("gamma", "name"), "base_name");
    CHECK(ini.line_exist("gamma", "d_only"));
}

void test_ini_parse_and_inherit()
{
    IniFromText src(kIni);
    CheckParsedIni(src.ini);
}

void test_ini_memory_roundtrip()
{
    IniFromText src(kIni);

    CMemoryWriter w;
    src.ini.save_as(w);
    CHECK(w.size() > 0u);

    // Saved form is flattened (inherited lines written out): reload and compare.
    IReader r(w.pointer(), w.size());
    CInifile reloaded(&r);
    CheckParsedIni(reloaded);
}

void test_ini_file_write_roundtrip(const fs::path& dir)
{
    const fs::path src_path = dir / "rt_src.ltx";
    const fs::path dst_path = dir / "rt_dst.ltx";

    // `[child]:parent` is accepted in read-only mode only (R_ASSERT in CInifile::Load): the writable
    // file starts from the flattened form save_as() produces.
    std::string flattened;
    {
        IniFromText src(kIni);
        CMemoryWriter w;
        src.ini.save_as(w);
        flattened.assign(reinterpret_cast<const char*>(w.pointer()), w.size());
    }
    CHECK(flattened.find("]:") == std::string::npos);
    WriteFile(src_path, flattened);
    {
        CInifile ini(src_path.string().c_str(), /*readOnly=*/false, /*loadAtStart=*/true, /*saveAtEnd=*/false);
        CHECK(ini.section_exist("child"));
        // CInifile::Load strips unquoted whitespace from values: a bare "new value" would read back
        // as "newvalue". Values with spaces must be quoted and read through r_string_wb.
        ini.w_string("child", "added", "new_value");
        ini.w_string("child", "added_q", "\"new value\"");
        ini.w_u32("fresh", "n", 123u);
        Fvector3 fresh_v;
        fresh_v.set(0.5f, 0.25f, -8.f);
        ini.w_fvector3("fresh", "v", fresh_v);
        // Rewriting an existing key needs override mode (R_ASSERT otherwise).
        ini.set_override_names(true);
        ini.w_string("base", "name", "renamed");
        CHECK(ini.save_as(dst_path.string().c_str()));
    }
    CHECK(fs::exists(dst_path));
    // CFileWriter(exclusive) used to pass SH_DENYWR (0) as the open() mode on POSIX: ----------.
    const fs::perms perms = fs::status(dst_path).permissions();
    CHECK((perms & fs::perms::owner_read) != fs::perms::none);
    CHECK((perms & fs::perms::owner_write) != fs::perms::none);
    {
        CInifile back(dst_path.string().c_str());
        CHECK_STR(back.r_string("child", "added"), "new_value");
        CHECK_STR(back.r_string_wb("child", "added_q").c_str(), "new value");
        CHECK_STR(back.r_string("child", "name"), "child_name");
        CHECK(back.r_u32("child", "count") == 42u);
        CHECK(back.r_u32("fresh", "n") == 123u);
        const Fvector3 v = back.r_fvector3("fresh", "v");
        CHECK_NEAR(v.x, 0.5, 1e-6);
        CHECK_NEAR(v.y, 0.25, 1e-6);
        CHECK_NEAR(v.z, -8.0, 1e-6);
        CHECK_STR(back.r_string("base", "name"), "renamed");
        CHECK_STR(back.r_string_wb("base", "quoted").c_str(), "hello world");
    }
    CHECK_STR(ReadFile(src_path), flattened); // source untouched (saveAtEnd = false)
}

// =============================================================================================
// CLocatorAPI: archives + -overlaypath

// `\` and `/` both become '/', runs of separators collapse: compares FS_Path::m_Path (VFS form,
// sometimes mixed after -overlaypath) with an OS path.
std::string Norm(std::string p)
{
    std::replace(p.begin(), p.end(), '\\', '/');
    std::string out;
    for (const char c : p)
    {
        if (c == '/' && !out.empty() && out.back() == '/')
            continue;
        out += c;
    }
    return out;
}

void PutU16(std::string& out, u16 v)
{
    out.append(reinterpret_cast<const char*>(&v), sizeof(v));
}
void PutU32(std::string& out, u32 v)
{
    out.append(reinterpret_cast<const char*>(&v), sizeof(v));
}
void PutChunk(std::string& out, u32 id, const std::string& body)
{
    PutU32(out, id);
    PutU32(out, static_cast<u32>(body.size()));
    out += body;
}

struct ArchEntry
{
    std::string name; // VFS form, relative to the entry point: `arch\hello.txt`
    std::string data;
    bool compress = false;
};

// Minimal X-Ray archive: [666 ini header][0 data blob][1 file table]. Every byte is
// inside a chunk, so open_chunk()'s chunk walk ends cleanly at EOF.
std::string BuildArchive(const std::vector<ArchEntry>& entries, const char* header_ini)
{
    std::string out;
    if (header_ini)
        PutChunk(out, CFS_HeaderChunkID, header_ini);

    const size_t blob_start = out.size() + 8;
    std::string blob, table;
    for (const ArchEntry& e : entries)
    {
        const u32 ptr = static_cast<u32>(blob_start + blob.size());
        std::string payload = e.data;
        if (e.compress && !e.data.empty())
        {
            const u32 worst = rtc_csize(static_cast<u32>(e.data.size()));
            std::string comp(worst, '\0');
            const size_t comp_sz = rtc_compress(comp.data(), comp.size(), e.data.data(), e.data.size());
            CHECK(comp_sz > 0u && comp_sz < e.data.size());
            comp.resize(comp_sz);
            payload = std::move(comp);
        }
        blob += payload;
        PutU16(table, static_cast<u16>(e.name.size() + 4 * sizeof(u32)));
        PutU32(table, static_cast<u32>(e.data.size()));  // size_real
        PutU32(table, static_cast<u32>(payload.size())); // size_compr (< size_real triggers rtc_decompress)
        PutU32(table, 0);                                // crc
        table += e.name;
        PutU32(table, ptr);
    }
    PutChunk(out, 0, blob);
    PutChunk(out, 1, table);
    return out;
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

std::string AliasPath(pcstr alias)
{
    FS_Path* p = nullptr;
    if (!FS.get_path(alias, &p) || !p)
        return "<no alias " + std::string(alias) + ">";
    return Norm(p->m_Path);
}

void test_locator_archives(const fs::path& root)
{
    // Loose files from the recursive `$game_data$` scan.
    CHECK(FS.exist("$game_data$", "loose.txt"));
    CHECK(FS.exist("$game_data$", "sub\\deep.txt"));
    CHECK_STR(ReadVfs("$game_data$", "loose.txt"), "loose file");
    CHECK_STR(ReadVfs("$game_data$", "sub\\deep.txt"), "deep file");

    // `.db` with an ini header (auto_load = true, entry_point = gamedata).
    CHECK(FS.exist("$game_data$", "arch\\hello.txt"));
    CHECK_STR(ReadVfs("$game_data$", "arch\\hello.txt"), "hello from db");
    CHECK_STR(ReadVfs("$game_data$", "arch\\nested\\two.txt"), "second entry");
    CHECK_STR(ReadVfs("$game_data$", "arch\\empty.txt"), "");

    // Header-less `.xdb`: mounted at `$fs_root$\gamedata\` (and not treated as encrypted ShoC .db).
    CHECK(FS.exist("$game_data$", "xdb\\only.txt"));
    CHECK_STR(ReadVfs("$game_data$", "xdb\\only.txt"), "from xdb");

    // `auto_load = false` archive: indexed as an archive, its files are not mounted.
    CHECK(!FS.exist("$game_data$", "lazy\\never.txt"));
    CHECK_STR(ReadVfs("$game_data$", "lazy\\never.txt"), "<missing>");

    // Missing file anywhere: no crash, nullptr.
    CHECK(!FS.exist("$game_data$", "arch\\nope.txt"));
    CHECK_STR(ReadVfs("$game_data$", "arch\\nope.txt"), "<missing>");

    // The archive files themselves are not registered as loose files.
    CHECK(!FS.exist("$arch_dir$", "a_header.db"));

    // fsgame.ltx in $fs_root$ is a plain file.
    CHECK(FS.exist("$fs_root$", "fsgame.ltx"));
    CHECK_STR(AliasPath("$fs_root$"), Norm(fs::canonical(root).string() + "/"));
}

void test_locator_overlaypath(const fs::path& root, const fs::path& overlay)
{
    const std::string base = Norm(fs::canonical(root).string() + "/");
    const std::string ov = Norm(overlay.string() + "/");

    // Not under `$app_data_root$`: untouched.
    CHECK_STR(AliasPath("$game_data$"), base + "gamedata/");

    // `$app_data_root$` and its children moved together.
    CHECK_STR(AliasPath("$app_data_root$"), ov + "appdata/");
    CHECK_STR(AliasPath("$game_saves$"), ov + "appdata/savedgames/");
    CHECK_STR(AliasPath("$screenshots$"), ov + "appdata/screenshots/");
    CHECK_STR(AliasPath("$downloads$"), ov + "appdata/");
    CHECK_STR(AliasPath("$logs$"), ov + "logs/");

    // A file written through the alias lands in the overlay, not next to fsgame.ltx.
    IWriter* w = FS.w_open("$game_saves$", "probe.sav");
    CHECK(w != nullptr);
    if (w)
    {
        w->w_string("saved");
        FS.w_close(w);
    }
    CHECK(fs::exists(overlay / "appdata" / "savedgames" / "probe.sav"));
    CHECK(!fs::exists(root / "appdata" / "savedgames" / "probe.sav"));
    CHECK(FS.exist("$game_saves$", "probe.sav"));
    CHECK_STR(ReadVfs("$game_saves$", "probe.sav"), "saved\r\n");

    // Files that were already in the overlay before start-up are indexed by the rescan.
    CHECK(FS.exist("$game_saves$", "pre_existing.sav"));
    CHECK_STR(ReadVfs("$game_saves$", "pre_existing.sav"), "old save");
}

void BuildGameTree(const fs::path& root, const fs::path& overlay)
{
    fs::create_directories(root / "gamedata" / "sub");
    fs::create_directories(root / "appdata");
    WriteFile(root / "gamedata" / "loose.txt", "loose file");
    WriteFile(root / "gamedata" / "sub" / "deep.txt", "deep file");

    WriteFile(root / "fsgame.ltx", "$arch_dir$ = false| false| $fs_root$\r\n"
                                   "$game_data$ = true| true| $fs_root$| gamedata\\\r\n"
                                   "$app_data_root$ = false| false| $fs_root$| appdata\\\r\n"
                                   "$game_saves$ = true| false| $app_data_root$| savedgames\\\r\n"
                                   "$screenshots$ = true| false| $app_data_root$| screenshots\\\r\n"
                                   "$downloads$ = false| false| $app_data_root$\r\n"
                                   "$logs$ = true| false| $app_data_root$| logs\\\r\n");

    WriteFile(root / "a_header.db", BuildArchive({{"arch\\hello.txt", "hello from db"},
                                                  {"arch\\nested\\two.txt", "second entry"},
                                                  {"arch\\empty.txt", ""}},
                                                 "[header]\r\nauto_load = true\r\nentry_point = gamedata\r\n"));
    WriteFile(root / "b_plain.xdb", BuildArchive({{"xdb\\only.txt", "from xdb"}}, nullptr));
    WriteFile(root / "c_lazy.db", BuildArchive({{"lazy\\never.txt", "never mounted"}},
                                               "[header]\r\nauto_load = false\r\nentry_point = gamedata\r\n"));

    fs::create_directories(overlay / "appdata" / "savedgames");
    WriteFile(overlay / "appdata" / "savedgames" / "pre_existing.sav", "old save");
}

bool HasLogFile(const fs::path& dir)
{
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(dir, ec))
    {
        const std::string name = entry.path().filename().string();
        if (name.starts_with("vfs_hardening_") && name.ends_with(".log"))
            return true;
    }
    return false;
}

void test_locator_lifecycle()
{
    TempDir root("vfs_root");
    TempDir overlay("vfs_overlay");
    CHECK(root.ok() && overlay.ok());
    if (!root.ok() || !overlay.ok())
        return;
    // -overlaypath takes the value up to the next space.
    CHECK(overlay.path().string().find(' ') == std::string::npos);

    BuildGameTree(root.path(), overlay.path());

    const std::string fsgame = (root.path() / "fsgame.ltx").string();
    const std::string params = "-overlaypath " + overlay.path().string();

    RegisterCoreHooks();
    Core.Initialize("vfs_hardening", params.c_str(), /*init_fs=*/true, fsgame.c_str());
    CHECK(xr_FS != nullptr);
    CHECK(xr_EFS != nullptr);
    if (xr_FS)
    {
        test_locator_archives(root.path());
        test_locator_overlaypath(root.path(), overlay.path());

        // CInifile needs the shared_str container (Core) and FS for file I/O.
        test_ini_parse_and_inherit();
        test_ini_memory_roundtrip();
        test_ini_file_write_roundtrip(root.path());
    }
    Core._destroy();

    // Full teardown: FS/EFS gone (LSan checks the rest at exit), the log was closed in the overlay.
    CHECK(xr_FS == nullptr);
    CHECK(xr_EFS == nullptr);
    CHECK(Core.Params == nullptr);
    CHECK(HasLogFile(overlay.path() / "logs"));
    CHECK(!fs::exists(root.path() / "appdata" / "logs"));
}

template <typename Fn>
void WithOverlayAppPath(const fs::path& fake_exe_dir, const fs::path& fsgame_path, const fs::path& overlay_appdata,
                        Fn&& fn)
{
    const std::string fsgame = fsgame_path.string();
    const std::string params = "-overlaypath " + overlay_appdata.string();

    RegisterCoreHooks();
    Core.Initialize("vfs_hardening", params.c_str(), /*init_fs=*/false, nullptr);
    xr_strcpy(Core.ApplicationPath, sizeof(Core.ApplicationPath), fake_exe_dir.string().c_str());
    ::core::GetVfsHooks().init_fs(fsgame.c_str(), /*mount=*/true);
    CHECK(xr_FS != nullptr);
    CHECK(xr_EFS != nullptr);
    if (xr_FS)
        fn();
    Core._destroy();
    CHECK(xr_FS == nullptr);
    CHECK(xr_EFS == nullptr);
    CHECK(Core.Params == nullptr);
}

void ConfigOverlayResolvesBundledXml()
{
    constexpr pcstr kOverlayFsgame = "$arch_dir$ = false| false| $fs_root$\r\n"
                                     "$game_data$ = false| true| $fs_root$| gamedata\\\r\n"
                                     "$game_shaders$ = true| true| $game_data$| shaders\\\r\n"
                                     "$game_config$ = true| false| $game_data$| configs\\\r\n"
                                     "$game_scripts$ = true| false| $game_data$| scripts\\\r\n"
                                     "$app_data_root$ = false| false| $fs_root$| appdata\\\r\n"
                                     "$logs$ = true| false| $app_data_root$| logs\\\r\n";

    // Case 1: .db archive + loose user override + macOS .app Resources overlay (missing text/ on disk).
    {
        TempDir tmp("vfs_cfg_overlay");
        CHECK(tmp.ok());
        if (!tmp.ok())
            return;

        const fs::path game_root = tmp.path() / "game_root";
        const fs::path fake_exe = tmp.path() / "OpenXRay.app" / "Contents" / "MacOS";
        const fs::path bundle_gamedata = tmp.path() / "OpenXRay.app" / "Contents" / "Resources" / "gamedata";
        const fs::path appdata_ov = tmp.path() / "appdata_ov";

        fs::create_directories(game_root / "gamedata" / "configs");
        fs::create_directories(game_root / "gamedata" / "scripts");
        fs::create_directories(game_root / "appdata");
        fs::create_directories(fake_exe);
        fs::create_directories(bundle_gamedata / "shaders" / "gpu");
        fs::create_directories(bundle_gamedata / "configs" / "text" / "rus");
        fs::create_directories(bundle_gamedata / "scripts");
        fs::create_directories(appdata_ov);

        WriteFile(game_root / "fsgame.ltx", kOverlayFsgame);
        WriteFile(game_root / "a_configs.db",
                  BuildArchive({{"configs\\text\\rus\\openxray.xml", "stale db xml"},
                                {"configs\\text\\rus\\ui_st_mm.xml", "vanilla db xml"},
                                {"scripts\\ui_main_menu.script", "stale db script"},
                                {"scripts\\vanilla_only.script", "vanilla db script"}},
                               "[header]\r\nauto_load = true\r\nentry_point = gamedata\r\n"));
        WriteFile(game_root / "gamedata" / "configs" / "openxray.ltx", "user loose ltx");
        WriteFile(game_root / "gamedata" / "scripts" / "user_mod.script", "user loose script");

        WriteFile(bundle_gamedata / "shaders" / "gpu" / "dummy.ps", "// gpu");
        WriteFile(bundle_gamedata / "configs" / "text" / "rus" / "openxray.xml",
                  "<string id=\"ui_mm_quit2macos\">macOS</string>");
        WriteFile(bundle_gamedata / "configs" / "openxray.ltx", "bundle ltx");
        WriteFile(bundle_gamedata / "configs" / ".gitattributes", "ignored");
        WriteFile(bundle_gamedata / "scripts" / "ui_main_menu.script", "bundle script");
        WriteFile(bundle_gamedata / "scripts" / "user_mod.script", "bundle user_mod");
        WriteFile(bundle_gamedata / "scripts" / ".gitattributes", "ignored");

        WithOverlayAppPath(fake_exe, game_root / "fsgame.ltx", appdata_ov,
                           [&]()
                           {
                               CHECK(FS.exist("$game_config$", "text\\rus\\openxray.xml"));
                               CHECK_STR(ReadVfs("$game_config$", "text\\rus\\openxray.xml"),
                                         "<string id=\"ui_mm_quit2macos\">macOS</string>");
                               CHECK(FS.exist("$game_config$", "text\\rus\\ui_st_mm.xml"));
                               CHECK_STR(ReadVfs("$game_config$", "text\\rus\\ui_st_mm.xml"), "vanilla db xml");
                               // Loose user/mod VFS_STANDARD_FILE retains precedence over bundle overlay.
                               CHECK_STR(ReadVfs("$game_config$", "openxray.ltx"), "user loose ltx");
                               CHECK(!FS.exist("$game_config$", ".gitattributes"));

                               CHECK(FS.exist("$game_scripts$", "ui_main_menu.script"));
                               CHECK_STR(ReadVfs("$game_scripts$", "ui_main_menu.script"), "bundle script");
                               CHECK(FS.exist("$game_scripts$", "vanilla_only.script"));
                               CHECK_STR(ReadVfs("$game_scripts$", "vanilla_only.script"), "vanilla db script");
                               CHECK_STR(ReadVfs("$game_scripts$", "user_mod.script"), "user loose script");
                               CHECK(!FS.exist("$game_scripts$", ".gitattributes"));

                               // Runtime rescan_pathes() must re-apply bundled config & script overlays.
                               FS_Path* cfg_path = nullptr;
                               CHECK(FS.get_path("$game_config$", &cfg_path) && cfg_path != nullptr);
                               FS_Path* scr_path = nullptr;
                               CHECK(FS.get_path("$game_scripts$", &scr_path) && scr_path != nullptr);
                               if (cfg_path && scr_path)
                               {
                                   cfg_path->m_Flags.set(FS_Path::flNeedRescan, true);
                                   scr_path->m_Flags.set(FS_Path::flNeedRescan, true);
                                   FS.rescan_pathes();
                                   CHECK_STR(ReadVfs("$game_config$", "text\\rus\\openxray.xml"),
                                             "<string id=\"ui_mm_quit2macos\">macOS</string>");
                                   CHECK_STR(ReadVfs("$game_config$", "openxray.ltx"), "user loose ltx");
                                   CHECK_STR(ReadVfs("$game_scripts$", "ui_main_menu.script"), "bundle script");
                                   CHECK_STR(ReadVfs("$game_scripts$", "user_mod.script"), "user loose script");
                               }

                               FS_FileSet fset;
                               const size_t count =
                                   FS.file_list(fset, "$game_config$", FS_ListFiles, "text\\rus\\*.xml");
                               CHECK(count == 2u);

                               xr_vector<pstr>* lst = FS.file_list_open("$game_config$", "text\\rus\\", FS_ListFiles);
                               CHECK(lst != nullptr);
                               if (lst)
                               {
                                   CHECK(lst->size() == 2u);
                                   FS.file_list_close(lst);
                               }
                           });
    }

    // Case 2: game_root lacks gamedata/configs/ and .db archives completely.
    {
        TempDir tmp("vfs_cfg_empty");
        CHECK(tmp.ok());
        if (!tmp.ok())
            return;

        const fs::path game_root = tmp.path() / "game_root";
        const fs::path fake_exe = tmp.path() / "bin";
        const fs::path overlay_gamedata = fake_exe / "gamedata";
        const fs::path appdata_ov = tmp.path() / "appdata_ov";

        fs::create_directories(game_root / "appdata");
        fs::create_directories(overlay_gamedata / "shaders" / "gpu");
        fs::create_directories(overlay_gamedata / "configs" / "text" / "rus");
        fs::create_directories(appdata_ov);

        WriteFile(game_root / "fsgame.ltx", kOverlayFsgame);
        WriteFile(overlay_gamedata / "shaders" / "gpu" / "dummy.ps", "// gpu");
        WriteFile(overlay_gamedata / "configs" / "text" / "rus" / "openxray.xml", "bundled only");

        WithOverlayAppPath(fake_exe, game_root / "fsgame.ltx", appdata_ov,
                           [&]()
                           {
                               CHECK(FS.exist("$game_config$", "text\\rus\\openxray.xml"));
                               CHECK_STR(ReadVfs("$game_config$", "text\\rus\\openxray.xml"), "bundled only");
                               FS_FileSet fset;
                               CHECK(FS.file_list(fset, "$game_config$", FS_ListFiles, "text\\rus\\*.xml") == 1u);
                           });
    }
}

void ShaderOverlayIgnoresStaleGlDirectory()
{
    constexpr pcstr kShaderFsgame = "$arch_dir$ = false| false| $fs_root$\r\n"
                                    "$game_data$ = false| true| $fs_root$| gamedata\\\r\n"
                                    "$game_shaders$ = true| true| $game_data$| shaders\\\r\n"
                                    "$game_config$ = true| false| $game_data$| configs\\\r\n"
                                    "$app_data_root$ = false| false| $fs_root$| appdata\\\r\n"
                                    "$logs$ = true| false| $app_data_root$| logs\\\r\n";

    TempDir tmp("vfs_shader_gl");
    CHECK(tmp.ok());
    if (!tmp.ok())
        return;

    const fs::path game_root = tmp.path() / "game_root";
    const fs::path fake_exe = tmp.path() / "bin";
    const fs::path overlay_gamedata = fake_exe / "gamedata";
    const fs::path appdata_ov = tmp.path() / "appdata_ov";

    fs::create_directories(game_root / "gamedata" / "shaders" / "gl");
    fs::create_directories(game_root / "appdata");
    fs::create_directories(overlay_gamedata / "shaders" / "gpu");
    fs::create_directories(appdata_ov);

    WriteFile(game_root / "fsgame.ltx", kShaderFsgame);
    WriteFile(game_root / "gamedata" / "shaders" / "gl" / "stale.ps", "stale gl");
    WriteFile(overlay_gamedata / "shaders" / "gpu" / "rain_patch_normal.ps", "bundle gpu");

    // Stale gamedata/shaders/gl/ must NOT suppress mounting shader_overlay_dir/shaders/gpu.
    WithOverlayAppPath(fake_exe, game_root / "fsgame.ltx", appdata_ov,
                       [&]()
                       {
                           CHECK(FS.exist("$game_shaders$", "gpu\\rain_patch_normal.ps"));
                           CHECK_STR(ReadVfs("$game_shaders$", "gpu\\rain_patch_normal.ps"), "bundle gpu");
                           CHECK_STR(Norm(fs::canonical(AliasPath("$game_shaders$")).string() + "/"),
                                     Norm(fs::canonical(overlay_gamedata / "shaders").string() + "/"));
                       });

    // Real loose gamedata/shaders/gpu/ in game_root keeps precedence over the overlay.
    fs::create_directories(game_root / "gamedata" / "shaders" / "gpu");
    WriteFile(game_root / "gamedata" / "shaders" / "gpu" / "rain_patch_normal.ps", "local gpu");
    WithOverlayAppPath(fake_exe, game_root / "fsgame.ltx", appdata_ov,
                       [&]()
                       {
                           CHECK_STR(ReadVfs("$game_shaders$", "gpu\\rain_patch_normal.ps"), "local gpu");
                           CHECK_STR(Norm(fs::canonical(AliasPath("$game_shaders$")).string() + "/"),
                                     Norm(fs::canonical(game_root / "gamedata" / "shaders").string() + "/"));
                       });
}

void test_locator_file_activity_mt()
{
    TempDir root("vfs_file_activity");
    CHECK(root.ok());
    if (!root.ok())
        return;

    fs::create_directories(root.path() / "gamedata" / "mt");
    fs::create_directories(root.path() / "appdata" / "logs");
    WriteFile(root.path() / "fsgame.ltx", "$arch_dir$ = false| false| $fs_root$\r\n"
                                          "$game_data$ = true| true| $fs_root$| gamedata\\\r\n"
                                          "$app_data_root$ = false| false| $fs_root$| appdata\\\r\n"
                                          "$logs$ = true| false| $app_data_root$| logs\\\r\n");

    constexpr size_t kFileCount = 4;
    std::array<std::string, kFileCount> names;
    std::array<std::string, kFileCount> payloads;
    for (size_t i = 0; i < kFileCount; ++i)
    {
        names[i] = "mt\\item_" + std::to_string(i) + ".txt";
        payloads[i] = "payload_for_item_" + std::to_string(i);
        WriteFile(root.path() / "gamedata" / "mt" / ("item_" + std::to_string(i) + ".txt"), payloads[i]);
    }

    const std::string fsgame = (root.path() / "fsgame.ltx").string();
    RegisterCoreHooks();
    Core.Initialize("vfs_hardening", "-file_activity", /*init_fs=*/true, fsgame.c_str());
    CHECK(xr_FS != nullptr);
    if (xr_FS)
    {
        CHECK(FS.m_Flags.test(CLocatorAPI::flDumpFileActivity));

        constexpr size_t kThreads = 4;
        constexpr size_t kIters = 64;
        std::array<size_t, kThreads> errors{};
        std::vector<std::thread> workers;
        workers.reserve(kThreads);

        for (size_t tid = 0; tid < kThreads; ++tid)
        {
            workers.emplace_back(
                [&, tid]()
                {
                    size_t bad = 0;
                    for (size_t iter = 0; iter < kIters; ++iter)
                    {
                        const size_t idx = (tid + iter) % kFileCount;
                        IReader* r = FS.r_open("$game_data$", names[idx].c_str());
                        if (!r)
                        {
                            ++bad;
                            continue;
                        }
                        const std::string got(static_cast<const char*>(r->pointer()), r->length());
                        if (got != payloads[idx])
                            ++bad;
                        FS.r_close(r);
                        if (r != nullptr)
                            ++bad;
                    }
                    errors[tid] = bad;
                });
        }

        for (std::thread& w : workers)
            w.join();

        for (size_t tid = 0; tid < kThreads; ++tid)
            CHECK_EQ(errors[tid], size_t{0});
    }
    Core._destroy();

    CHECK(xr_FS == nullptr);
    CHECK(xr_EFS == nullptr);
    CHECK(Core.Params == nullptr);
}

void test_stream_reader_close_and_unload_archive()
{
    TempDir root("vfs_unload");
    CHECK(root.ok());
    if (!root.ok())
        return;

    fs::create_directories(root.path() / "gamedata");
    fs::create_directories(root.path() / "appdata" / "savedgames");
    fs::create_directories(root.path() / "appdata" / "logs");
    WriteFile(root.path() / "gamedata" / "loose.txt", "loose payload");
    WriteFile(root.path() / "fsgame.ltx", "$arch_dir$ = false| false| $fs_root$\r\n"
                                          "$game_data$ = true| true| $fs_root$| gamedata\\\r\n"
                                          "$app_data_root$ = false| false| $fs_root$| appdata\\\r\n"
                                          "$game_saves$ = true| false| $app_data_root$| savedgames\\\r\n"
                                          "$logs$ = true| false| $app_data_root$| logs\\\r\n");
    WriteFile(root.path() / "multi.db",
              BuildArchive(
                  {{"unld\\one.txt", "entry one"}, {"unld\\two.txt", "entry two"}, {"unld\\three.txt", "entry three"}},
                  "[header]\r\nauto_load = true\r\nentry_point = gamedata\r\n"));

    const std::string fsgame = (root.path() / "fsgame.ltx").string();
    RegisterCoreHooks();
    Core.Initialize("vfs_hardening", "", /*init_fs=*/true, fsgame.c_str());
    CHECK(xr_FS != nullptr);
    if (xr_FS)
    {
        // 1. r_close(CStreamReader*&) must close and null out the caller's pointer (archive & loose file).
        {
            CStreamReader* sr = FS.rs_open("$game_data$", "unld\\one.txt");
            CHECK(sr != nullptr);
            if (sr)
            {
                std::string buf(sr->length(), '\0');
                sr->r(buf.data(), buf.size());
                CHECK_STR(buf, "entry one");
                FS.r_close(sr);
                CHECK(sr == nullptr);
                FS.r_close(sr); // closing nullptr is a safe no-op
                CHECK(sr == nullptr);
            }

            CStreamReader* loose_sr = FS.rs_open("$game_data$", "loose.txt");
            CHECK(loose_sr != nullptr);
            if (loose_sr)
            {
                std::string buf(loose_sr->length(), '\0');
                loose_sr->r(buf.data(), buf.size());
                CHECK_STR(buf, "loose payload");
                FS.r_close(loose_sr);
                CHECK(loose_sr == nullptr);
            }
        }

        // 2. Concurrent VFS reads/listing vs w_open/w_close mutations under m_files_lock.
        {
            constexpr size_t kThreads = 4;
            constexpr size_t kIters = 32;
            std::array<size_t, kThreads> errors{};
            std::vector<std::thread> workers;
            workers.reserve(kThreads);

            for (size_t tid = 0; tid < kThreads; ++tid)
            {
                workers.emplace_back(
                    [&, tid]()
                    {
                        size_t bad = 0;
                        for (size_t iter = 0; iter < kIters; ++iter)
                        {
                            if ((tid & 1u) == 0)
                            {
                                if (!FS.exist("$game_data$", "unld\\two.txt"))
                                    ++bad;
                                IReader* r = FS.r_open("$game_data$", "unld\\three.txt");
                                if (!r)
                                {
                                    ++bad;
                                }
                                else
                                {
                                    const std::string got(static_cast<const char*>(r->pointer()), r->length());
                                    if (got != "entry three")
                                        ++bad;
                                    FS.r_close(r);
                                }
                                FS_FileSet listing;
                                if (FS.file_list(listing, "$game_data$", FS_ListFiles, "unld\\*.txt") != 3u)
                                    ++bad;
                            }
                            else
                            {
                                const std::string fname =
                                    "mt_" + std::to_string(tid) + "_" + std::to_string(iter % 4) + ".sav";
                                IWriter* w = FS.w_open("$game_saves$", fname.c_str());
                                if (!w)
                                {
                                    ++bad;
                                }
                                else
                                {
                                    w->w_string("save_data");
                                    FS.w_close(w);
                                    if (!FS.exist("$game_saves$", fname.c_str()))
                                        ++bad;
                                }
                            }
                        }
                        errors[tid] = bad;
                    });
            }

            for (std::thread& w : workers)
                w.join();
            for (size_t tid = 0; tid < kThreads; ++tid)
                CHECK_EQ(errors[tid], size_t{0});
        }

        // 3. unload_archive() must remove ALL entries belonging to the unloaded archive (not break on first).
        CHECK(FS.exist("$game_data$", "unld\\one.txt"));
        CHECK(FS.exist("$game_data$", "unld\\two.txt"));
        CHECK(FS.exist("$game_data$", "unld\\three.txt"));

        bool unloaded = false;
        for (auto& arch : FS.m_archives)
        {
            if (arch.path.c_str() && std::strstr(arch.path.c_str(), "multi.db") != nullptr)
            {
                FS.unload_archive(arch);
                unloaded = true;
                break;
            }
        }
        CHECK(unloaded);
        CHECK(!FS.exist("$game_data$", "unld\\one.txt"));
        CHECK(!FS.exist("$game_data$", "unld\\two.txt"));
        CHECK(!FS.exist("$game_data$", "unld\\three.txt"));
        CHECK(FS.exist("$game_data$", "loose.txt"));
    }
    Core._destroy();

    CHECK(xr_FS == nullptr);
    CHECK(xr_EFS == nullptr);
    CHECK(Core.Params == nullptr);
}

void test_locator_compressed_archive_mt()
{
    // Uninitialized CLocatorAPI reports 0.0 init time.
    {
        CLocatorAPI uninit_fs;
        CHECK(uninit_fs.GetInitTimeMs() == 0.0);
    }

    TempDir root("vfs_mt_comp");
    CHECK(root.ok());
    if (!root.ok())
        return;

    fs::create_directories(root.path() / "gamedata");
    fs::create_directories(root.path() / "appdata" / "logs");
    WriteFile(root.path() / "fsgame.ltx", "$arch_dir$ = false| false| $fs_root$\r\n"
                                          "$game_data$ = true| true| $fs_root$| gamedata\\\r\n"
                                          "$app_data_root$ = false| false| $fs_root$| appdata\\\r\n"
                                          "$logs$ = true| false| $app_data_root$| logs\\\r\n");

    constexpr size_t kEntryCount = 8;
    std::array<std::string, kEntryCount> names;
    std::array<std::string, kEntryCount> payloads;
    std::vector<ArchEntry> entries;
    entries.reserve(kEntryCount);
    for (size_t i = 0; i < kEntryCount; ++i)
    {
        names[i] = "mt_comp\\blob_" + std::to_string(i) + ".bin";
        const std::string pattern = "openxray_vfs_mt_entry_" + std::to_string(i) + "_0123456789abcdef_";
        const size_t target_len = 2048u + i * 512u;
        while (payloads[i].size() < target_len)
            payloads[i] += pattern;
        payloads[i].resize(target_len);
        entries.push_back(ArchEntry{names[i], payloads[i], true});
    }

    WriteFile(root.path() / "comp_mt.db",
              BuildArchive(entries, "[header]\r\nauto_load = true\r\nentry_point = gamedata\r\n"));

    const std::string fsgame = (root.path() / "fsgame.ltx").string();
    RegisterCoreHooks();
    Core.Initialize("vfs_hardening", "", /*init_fs=*/true, fsgame.c_str());
    CHECK(xr_FS != nullptr);
    if (xr_FS)
    {
        CHECK(std::isfinite(FS.GetInitTimeMs()));
        CHECK(FS.GetInitTimeMs() >= 0.0);

        constexpr size_t kThreads = 8;
        constexpr size_t kIters = 250;
        std::array<size_t, kThreads> errors{};
        std::vector<std::thread> workers;
        workers.reserve(kThreads);

        for (size_t tid = 0; tid < kThreads; ++tid)
        {
            workers.emplace_back(
                [&, tid]()
                {
                    size_t bad = 0;
                    for (size_t iter = 0; iter < kIters; ++iter)
                    {
                        const size_t idx = (tid + iter) % kEntryCount;
                        string_path fn_buf{};
                        if (!FS.exist(fn_buf, "$game_data$", names[idx].c_str()))
                        {
                            ++bad;
                            continue;
                        }
                        if ((iter % 10u) == 0u && FS.exist("$game_data$", "mt_comp\\does_not_exist.bin"))
                        {
                            ++bad;
                            continue;
                        }
                        IReader* r = FS.r_open("$game_data$", names[idx].c_str());
                        if (!r)
                        {
                            ++bad;
                            continue;
                        }
                        if (static_cast<size_t>(r->length()) != payloads[idx].size() ||
                            std::memcmp(r->pointer(), payloads[idx].data(), payloads[idx].size()) != 0)
                        {
                            ++bad;
                        }
                        FS.r_close(r);
                        if (r != nullptr)
                            ++bad;
                    }
                    errors[tid] = bad;
                });
        }

        for (std::thread& w : workers)
            w.join();
        for (size_t tid = 0; tid < kThreads; ++tid)
            CHECK_EQ(errors[tid], size_t{0});

        // Exercise lock_rescan / MarkRescanNeeded / unlock_rescan synchronization.
        FS_Path* gd_path = nullptr;
        CHECK(FS.get_path("$game_data$", &gd_path) && gd_path != nullptr);
        if (gd_path)
        {
            FS.lock_rescan();
            gd_path->rescan_path_cb();
            CHECK(FS.m_Flags.is(CLocatorAPI::flNeedRescan));
            FS.unlock_rescan();
            CHECK(!FS.m_Flags.is(CLocatorAPI::flNeedRescan));
        }

        FS.MarkRescanNeeded();
        CHECK(FS.exist("$game_data$", names[0].c_str()));
        CHECK(!FS.m_Flags.is(CLocatorAPI::flNeedRescan));
    }
    Core._destroy();

    CHECK(xr_FS == nullptr);
    CHECK(xr_EFS == nullptr);
    CHECK(Core.Params == nullptr);
}

void test_vfs_audit_regressions()
{
    // 1. TryParseArchiveHeader rejects entry_size < ELEMENTS_SIZE without unsigned underflow
    {
        std::string bad;
        PutU16(bad, static_cast<u16>(CLocatorAPI::archive_file_header::ELEMENTS_SIZE - 1));
        PutU32(bad, 10u);
        PutU32(bad, 10u);
        PutU32(bad, 0u);
        PutU32(bad, 0u);
        IReader reader(bad.data(), bad.size());
        CLocatorAPI::archive_file_header hdr;
        CHECK(!CLocatorAPI::TryParseArchiveHeader(reader, hdr));
    }

    // 2. CInifile null-safety, FSType::Any, POSIX '/' normalization, dir_delete, CStreamReader::r_stringZ
    TempDir root("vfs_audit_reg");
    CHECK(root.ok());
    if (!root.ok())
        return;

    fs::create_directories(root.path() / "gamedata" / "configs" / "nested");
    fs::create_directories(root.path() / "appdata" / "logs");
    WriteFile(root.path() / "fsgame.ltx", "$arch_dir$ = false| false| $fs_root$\r\n"
                                          "$game_data$ = true| true| $fs_root$| gamedata\\\r\n"
                                          "$app_data_root$ = false| false| $fs_root$| appdata\\\r\n"
                                          "$logs$ = true| false| $app_data_root$| logs\\\r\n");
    WriteFile(root.path() / "gamedata" / "configs" / "nested" / "sample.ltx", "[s]\nk = 1\n");

    // External-only file outside VFS tree
    const fs::path extFile = root.path() / "external_only.txt";
    WriteFile(extFile, "ext");

    // Stream file with strings crossing a small window boundary (> 4096 bytes page granularity test)
    const fs::path streamFile = root.path() / "gamedata" / "stream_z.bin";
    {
        std::string blob;
        blob.append(4090, 'a');
        blob.push_back('\0');
        blob.append("cross_boundary_string");
        blob.push_back('\0');
        WriteFile(streamFile, blob);
    }
    const fs::path emptyStreamFile = root.path() / "gamedata" / "empty_stream.bin";
    WriteFile(emptyStreamFile, "");
    const fs::path exactStreamFile = root.path() / "gamedata" / "exact_window.bin";
    const std::string exactPayload(4096u, 'Z');
    WriteFile(exactStreamFile, exactPayload);

    const std::string fsgame = (root.path() / "fsgame.ltx").string();
    RegisterCoreHooks();
    Core.Initialize("vfs_hardening", "", /*init_fs=*/true, fsgame.c_str());
    CHECK(xr_FS != nullptr);
    if (xr_FS)
    {
        // CInifile null-key / null-section safety + mixed-case section_exist / line_exist
        {
            IniFromText src(kIni);
            CHECK(!src.ini.section_exist(nullptr));
            CHECK(!src.ini.line_exist(nullptr, "name"));
            CHECK(!src.ini.line_exist("base", nullptr));
            CHECK(!src.ini.r_section("base").line_exist(nullptr));
            CHECK(src.ini.section_exist("MiXeD"));
            CHECK(src.ini.line_exist("MiXeD", "Key"));
            CHECK(!src.ini.line_exist("MiXeD", "key"));
        }

        // Forward-slash VFS lookup via update_path + exist + r_open
        string_path fwd_path{};
        FS.update_path(fwd_path, "$game_data$", "configs/nested/sample.ltx");
        CHECK(FS.exist(fwd_path, FSType::Virtual));
        CHECK(FS.exist(fwd_path, FSType::Any));
        CHECK(FS.exist(extFile.string().c_str(), FSType::External));
        CHECK(FS.exist(extFile.string().c_str(), FSType::Any));

        IReader* r = FS.r_open(fwd_path);
        CHECK(r != nullptr);
        if (r)
        {
            FS.r_close(r);
            CHECK(r == nullptr);
        }

        // CStreamReader::r_stringZ reading strings across a 4096+ byte boundary
        CStreamReader* sr = FS.rs_open("$game_data$", "stream_z.bin");
        CHECK(sr != nullptr);
        if (sr)
        {
            shared_str s1, s2;
            sr->r_stringZ(s1);
            sr->r_stringZ(s2);
            CHECK_EQ(s1.size(), size_t{4090});
            CHECK_STR(s2.c_str(), "cross_boundary_string");
            FS.r_close(sr);
            CHECK(sr == nullptr);
        }

        // CStreamReader on 0-byte file and exact-window-size file (no hang, no memcpy(nullptr, 0))
        {
            CStreamReader* empty_sr = FS.rs_open("$game_data$", "empty_stream.bin");
            CHECK(empty_sr != nullptr);
            if (empty_sr)
            {
                CHECK_EQ(empty_sr->length(), size_t{0});
                CHECK(empty_sr->eof());
                u8 dummy = 0;
                empty_sr->r(&dummy, 0);
                FS.r_close(empty_sr);
                CHECK(empty_sr == nullptr);
            }

            CStreamReader* exact_sr = FS.rs_open("$game_data$", "exact_window.bin");
            CHECK(exact_sr != nullptr);
            if (exact_sr)
            {
                CHECK_EQ(exact_sr->length(), size_t{4096});
                std::string out(4096u, '\0');
                exact_sr->r(out.data(), out.size());
                CHECK_STR(out, exactPayload);
                CHECK(exact_sr->eof());
                CHECK_EQ(exact_sr->tell(), size_t{4096});
                CHECK_EQ(exact_sr->elapsed(), intptr_t{0});
                exact_sr->r(out.data(), 0);
                FS.r_close(exact_sr);
                CHECK(exact_sr == nullptr);
            }
        }

        // dir_delete frees indexed strings cleanly (checked under LSan)
        string_path nested_dir{};
        FS.update_path(nested_dir, "$game_data$", "configs\\nested\\");
        CHECK(FS.dir_delete(nested_dir, true));
        CHECK(!FS.exist("$game_data$", "configs\\nested\\sample.ltx"));
    }
    Core._destroy();
}
} // namespace

int main()
{
    test_join_and_parent_helpers();
    test_resolve_cli_wins_without_probe();
    test_resolve_env_beats_cwd();
    test_resolve_cwd_beats_everything_below();
    test_resolve_app_bundle_sibling();
    test_resolve_home_games_then_applications();
    test_resolve_pref_dir_fallback_and_probe_order();
    test_shader_overlay_priority();
    test_shader_overlay_bundle_dedup();

    test_config_save_path_accepts();
    test_config_save_path_rejects();

    test_atomic_write_replace();
    test_atomic_write_failures_keep_target();

    test_locator_lifecycle(); // also runs the CInifile tests inside the Core/FS lifetime
    ConfigOverlayResolvesBundledXml();
    ShaderOverlayIgnoresStaleGlDirectory();
    test_locator_file_activity_mt();
    test_stream_reader_close_and_unload_archive();
    test_locator_compressed_archive_mt();
    test_vfs_audit_regressions();

    return xr_test::finish("vfs_hardening");
}
