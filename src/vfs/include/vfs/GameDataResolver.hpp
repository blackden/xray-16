#pragma once

// L0 `vfs` (M2.2 #24): where is `fsgame.ltx` and is there an OpenXRay shader overlay.
// Pure and deterministic: every environment fact comes in through GameDataQuery
// (paths, env, `exists` probe), so the precedence is unit-testable without a real disk.

#include <functional>

#include "core/xr_types.h"
#include "xrCommon/xr_string.h"

namespace xray::vfs
{
struct GameDataQuery
{
    pcstr cli_fsltx = nullptr;            // `-fsltx <path>` value
    pcstr env_fsltx = nullptr;            // $OPENXRAY_FSGAME_LTX
    pcstr cwd = nullptr;                  // current working directory
    pcstr exe_dir = nullptr;              // directory of the executable (core::GetExecutableDir)
    pcstr home_dir = nullptr;             // $HOME
    pcstr pref_dir = nullptr;             // core::GetUserPrefDir; nullptr = caller resolves it lazily
    pcstr install_dataroot_dir = nullptr; // CMAKE_INSTALL_FULL_DATAROOTDIR
    std::function<bool(pcstr)> exists;    // file/dir probe; empty = nothing exists
};

enum class GameDataSource
{
    Cli,              // (1) -fsltx
    Env,              // (2) OPENXRAY_FSGAME_LTX
    Cwd,              // (3) <cwd>/fsgame.ltx
    AppBundleSibling, // (4) <dir containing X.app>/STALKER-CoP/fsgame.ltx
    HomeGames,        // (5) <home>/Games/STALKER-CoP/fsgame.ltx
    Applications,     // (6) /Applications/... or <home>/Applications/...
    PrefDir,          // (7) <pref_dir>/fsgame.ltx, legacy symlink fallback
};

struct GameDataPaths
{
    xr_string fsgame_ltx;         // path to open; for PrefDir empty when pref_dir was not given
    xr_string game_root;          // directory of fsgame_ltx ("" = relative to the CWD)
    xr_string shader_overlay_dir; // a `gamedata` dir that has `shaders/gpu`, "" = none found
    xr_string appdata_root;       // pref_dir as given (writable per-user root), may be ""
    GameDataSource source = GameDataSource::PrefDir;
};

GameDataPaths ResolveGameData(const GameDataQuery& query);

// Helpers exposed for tests.
xr_string JoinPath(pcstr dir, pcstr name); // "a" + "b" -> "a/b", keeps a single '/'
xr_string ParentDir(pcstr path);           // "a/b/c" -> "a/b", "c" -> "", "/c" -> "/"
} // namespace xray::vfs
