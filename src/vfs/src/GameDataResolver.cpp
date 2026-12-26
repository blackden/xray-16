#include "stdafx.h"

#include "vfs/GameDataResolver.hpp"

#include <algorithm>
#include <utility>

namespace xray::vfs
{
namespace
{
constexpr pcstr FSGAME_LTX = "fsgame.ltx";
constexpr pcstr GAME_DIR = "STALKER-CoP";

bool has(pcstr s)
{
    return s && s[0];
}

xr_string strip_trailing_slashes(pcstr path)
{
    xr_string p = path ? path : "";
    while (p.size() > 1 && p.back() == '/')
        p.pop_back();
    return p;
}
} // namespace

xr_string JoinPath(pcstr dir, pcstr name)
{
    xr_string result = dir ? dir : "";
    if (!has(name))
        return result;
    if (!result.empty())
    {
        if (result.back() != '/')
            result += '/';
        while (*name == '/')
            ++name;
    }
    result += name;
    return result;
}

xr_string ParentDir(pcstr path)
{
    const xr_string p = strip_trailing_slashes(path);
    const auto pos = p.rfind('/');
    if (pos == xr_string::npos)
        return "";
    if (pos == 0)
        return "/";
    return p.substr(0, pos);
}

GameDataPaths ResolveGameData(const GameDataQuery& query)
{
    const auto exists = [&query](const xr_string& path) { return query.exists && query.exists(path.c_str()); };

    GameDataPaths out;
    out.appdata_root = has(query.pref_dir) ? query.pref_dir : "";

    // macOS bundle: <parent>/X.app/Contents/{MacOS,Resources}. The executable lives in `MacOS`, but
    // core::GetExecutableDir() (Core.ApplicationPath) returns `Contents/Resources/` for bundled apps.
    // Kept platform-neutral on purpose: pure string logic, unit-testable on Linux.
    xr_string bundle_contents, bundle_parent;
    if (has(query.exe_dir))
    {
        const xr_string exe_dir = strip_trailing_slashes(query.exe_dir);
        if (exe_dir.ends_with("/Contents/MacOS") || exe_dir.ends_with("/Contents/Resources"))
        {
            const xr_string contents = ParentDir(exe_dir.c_str());
            const xr_string app = ParentDir(contents.c_str());
            if (app.ends_with(".app"))
            {
                bundle_contents = contents;
                bundle_parent = ParentDir(app.c_str());
            }
        }
    }

    const auto pick = [&out](xr_string ltx, GameDataSource source)
    {
        out.fsgame_ltx = std::move(ltx);
        out.source = source;
    };
    const auto game_dir_ltx = [](pcstr base) { return JoinPath(JoinPath(base, GAME_DIR).c_str(), FSGAME_LTX); };

    if (has(query.cli_fsltx))
        pick(query.cli_fsltx, GameDataSource::Cli); // explicit: no existence probe, caller reports a miss
    else if (has(query.env_fsltx))
        pick(query.env_fsltx, GameDataSource::Env);
    else
    {
        struct Candidate
        {
            xr_string path;
            GameDataSource source;
        };
        xr_vector<Candidate> candidates;
        if (has(query.cwd))
            candidates.push_back({JoinPath(query.cwd, FSGAME_LTX), GameDataSource::Cwd});
        if (!bundle_parent.empty())
            candidates.push_back({game_dir_ltx(bundle_parent.c_str()), GameDataSource::AppBundleSibling});
        if (has(query.home_dir))
            candidates.push_back({game_dir_ltx(JoinPath(query.home_dir, "Games").c_str()), GameDataSource::HomeGames});
        candidates.push_back({game_dir_ltx("/Applications"), GameDataSource::Applications});
        if (has(query.home_dir))
        {
            candidates.push_back(
                {game_dir_ltx(JoinPath(query.home_dir, "Applications").c_str()), GameDataSource::Applications});
        }

        bool found = false;
        for (const Candidate& candidate : candidates)
        {
            if (exists(candidate.path))
            {
                pick(candidate.path, candidate.source);
                found = true;
                break;
            }
        }
        if (!found)
            pick(has(query.pref_dir) ? JoinPath(query.pref_dir, FSGAME_LTX) : xr_string{}, GameDataSource::PrefDir);
    }
    out.game_root = ParentDir(out.fsgame_ltx.c_str());

    // OpenXRay GL shaders shipped next to the binary / in the source tree / in the install prefix.
    xr_vector<xr_string> overlays;
    const auto add_overlay = [&overlays](xr_string dir)
    {
        // exe_dir == Contents/Resources yields the bundle overlay twice; probe each dir once.
        if (std::find(overlays.begin(), overlays.end(), dir) == overlays.end())
            overlays.push_back(std::move(dir));
    };
    if (!bundle_contents.empty())
        add_overlay(JoinPath(JoinPath(bundle_contents.c_str(), "Resources").c_str(), "gamedata"));
    if (has(query.exe_dir))
        add_overlay(JoinPath(strip_trailing_slashes(query.exe_dir).c_str(), "gamedata"));
    if (has(query.cwd))
        add_overlay(JoinPath(query.cwd, "res/gamedata"));
    if (has(query.install_dataroot_dir))
        add_overlay(JoinPath(query.install_dataroot_dir, "openxray/gamedata"));
    for (const xr_string& overlay : overlays)
    {
        if (exists(JoinPath(overlay.c_str(), "shaders/gpu")))
        {
            out.shader_overlay_dir = overlay;
            break;
        }
    }
    return out;
}
} // namespace xray::vfs
