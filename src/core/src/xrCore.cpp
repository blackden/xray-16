// xrCore.cpp : Defines the entry point for the DLL application.
//
#include "stdafx.h"
#pragma hdrstop

#if defined(XR_PLATFORM_POSIX)
#include <sys/types.h>
#include <sys/stat.h>
#include <pwd.h>
#include <unistd.h>
#endif
#include "core/xrCore.h"
#include "core/_std_extensions.h"
#include "core/Debug/FlightRecorder.h"
#include "core/Threading/TaskManager.hpp"
#include "core/OsPaths.h"
#include "core/Text/StringConversion.hpp"

#include <cstdlib>

#if __has_include(".GitInfo.hpp")
#include ".GitInfo.hpp"
#endif

#include "core/Compression/compression_ppmd_stream.h"
extern compression::ppmd::stream* trained_model;

xrCore Core;

pcstr xrCore::SelectPosixLoginName(pcstr pw_name, pcstr pw_gecos, pcstr env_user, pcstr env_logname) noexcept
{
    for (pcstr candidate : {pw_name, env_user, env_logname, pw_gecos})
    {
        if (candidate && candidate[0] != '\0')
            return candidate;
    }
    return nullptr;
}

static u32 init_counter = 0;

#define DO_EXPAND(...) __VA_ARGS__##1
#define EXPAND(VAL) DO_EXPAND(VAL)

#ifdef CI
#if EXPAND(CI) == 1
#undef CI
#endif
#endif

#ifdef APPVEYOR
#if EXPAND(APPVEYOR) == 1
#undef APPVEYOR
#endif
#endif

#ifdef GITHUB_ACTIONS
#if EXPAND(GITHUB_ACTIONS) == 1
#undef GITHUB_ACTIONS
#endif
#endif

#ifndef GIT_INFO_CURRENT_COMMIT
#define GIT_INFO_CURRENT_COMMIT "unknown"
#endif

#ifndef GIT_INFO_CURRENT_BRANCH
#define GIT_INFO_CURRENT_BRANCH "unknown"
#endif

const pcstr xrCore::buildDate = __DATE__;
const pcstr xrCore::buildCommit = GIT_INFO_CURRENT_COMMIT;
const pcstr xrCore::buildBranch = GIT_INFO_CURRENT_BRANCH;

void SanitizeString(pcstr str)
{
    pstr mut_str = const_cast<pstr>(str);

    while (*mut_str != '\0')
    {
        if (static_cast<u8>(*mut_str) < 32)
        {
            *mut_str = '_';
        }
        else
        {
            switch (*mut_str)
            {
            case '\\':
            case '/':
            case ':':
            case '*':
            case '?':
            case '"':
            case '<':
            case '>':
            case '|':
            case ',':
            case '.':
                *mut_str = '_';
                break;
            default:
                break;
            }
        }
        ++mut_str;
    }
}

xrCore::xrCore()
    : ApplicationName{}, ApplicationPath{}, WorkingPath{}, UserName{}, CompName{}, Params(nullptr), dwFrame(0),
      PluginMode(false)
{
    CalculateBuildId();
}

void xrCore::CalculateBuildId()
{
    const int startDay = 31;
    const int startMonth = 1;
    const int startYear = 1999;
    const char* monthId[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    const int daysInMonth[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int days;
    int months = 0;
    int years;
    string16 month;
    string256 buffer;
    xr_strcpy(buffer, buildDate);
    sscanf(buffer, "%s %d %d", month, &days, &years);
    for (int i = 0; i < 12; i++)
    {
        if (xr_stricmp(monthId[i], month))
            continue;
        months = i;
        break;
    }
    buildId = (years - startYear) * 365 + days - startDay;
    for (int i = 0; i < months; i++)
        buildId += daysInMonth[i];
    for (int i = 0; i < startMonth - 1; i++)
        buildId -= daysInMonth[i];
}

void xrCore::PrintBuildInfo()
{
    Msg("%s %s build %d, %s (%s)", ApplicationName, XRAY_BUILD_CONFIGURATION, buildId, buildDate,
        XRAY_BUILD_CONFIGURATION2);

    pcstr name = "Custom";
    pcstr buildUniqueId = nullptr;
    pcstr buildId = nullptr;
    pcstr builder = nullptr;
    pcstr commit = GetBuildCommit();
    pcstr branch = GetBuildBranch();

#if defined(CI)
#if defined(APPVEYOR)
    name = "AppVeyor";
    buildUniqueId = APPVEYOR_BUILD_ID;
    buildId = APPVEYOR_BUILD_VERSION;
    builder = APPVEYOR_ACCOUNT_NAME;
#elif defined(GITHUB_ACTIONS)
    name = "GitHub Actions";
    buildUniqueId = GITHUB_RUN_ID;
    buildId = GITHUB_RUN_NUMBER;
    builder = GITHUB_REPOSITORY;
#else
#pragma TODO("PrintBuildInfo for other CIs")
    name = "CI";
    builder = "Unknown CI";
#endif
#endif

    string512 buf;
    strconcat(buf, name, " build "); // "%s build "

    if (buildId)
    {
        strconcat(buf, buf, buildId, " "); // "id "
        if (buildUniqueId)
            strconcat(buf, buf, "(", buildUniqueId, ") "); // "(unique id) "
    }

    strconcat(buf, buf, "from commit[", commit, "]"); // "from commit[hash]"
    strconcat(buf, buf, " branch[", branch, "]");     // " branch[name]"

    if (builder)
        strconcat(buf, buf, " (built by ", builder, ")"); // " (built by builder)"

    Log(buf); // "%s build %s from commit[%s] branch[%s] (built by %s)"
}

void xrCore::Initialize(pcstr _ApplicationName, pcstr commandLine, bool init_fs, pcstr fs_fname, bool plugin)
{
    ZoneScoped;
    xr_strcpy(ApplicationName, _ApplicationName);
    PrintBuildInfo();

    if (0 == init_counter)
    {
#if defined(XR_ARCHITECTURE_X64)
        R_ASSERT2(CPU::HasSSE2, "Your CPU must support SSE2.");
#endif

        PluginMode = plugin;
        if (commandLine)
            Params = xr_strdup(commandLine);
        else
            Params = xr_strdup("");

#if defined(XR_PLATFORM_POSIX)
        // Pure OS lookup (M2.4 #26): executable dir, else the per-user data dir.
        if (!core::GetExecutableDir(ApplicationPath, sizeof(ApplicationPath)))
            core::GetUserPrefDir("GSC Game World", "S.T.A.L.K.E.R. - Call of Pripyat", ApplicationPath,
                                 sizeof(ApplicationPath));
#else
#error Select or add implementation for your platform
#endif

#ifdef _EDITOR
        // working path
        if (strstr(Params, "-wf"))
        {
            string_path c_name;
            sscanf(strstr(Core.Params, "-wf ") + 4, "%[^ ] ", c_name);
            SetCurrentDirectory(c_name);
        }
#endif

#if defined(XR_PLATFORM_POSIX)
        getcwd(WorkingPath, sizeof(WorkingPath));
#else
#error Select or add implementation for your platform
#endif

#if defined(XR_PLATFORM_POSIX)
        uid_t uid = geteuid();
        struct passwd* pw = getpwuid(uid);
        const pcstr raw_name = SelectPosixLoginName(pw ? pw->pw_name : nullptr, pw ? pw->pw_gecos : nullptr,
                                                    std::getenv("USER"), std::getenv("LOGNAME"));
        if (raw_name && raw_name[0] != '\0')
        {
            const xr_string cp1251_name = StringFromUTF8(raw_name, Cp1251Locale());
            std::strncpy(UserName, cp1251_name.c_str(), sizeof(UserName) - 1);
            UserName[sizeof(UserName) - 1] = '\0';
        }
        else
            Msg("! Failed to get user name");

        if (gethostname(CompName, sizeof(CompName)) == 0)
            CompName[sizeof(CompName) - 1] = '\0';
        else
            Msg("! Failed to get computer name");
#else
#error Select or add implementation for your platform
#endif

        SanitizeString(UserName);
        SanitizeString(CompName);

        auto is_usable_name = [](pcstr str)
        {
            if (!str || !str[0])
                return false;
            for (pcstr p = str; *p; ++p)
            {
                if (*p != '_' && *p != '?')
                    return true;
            }
            return false;
        };

        if (!is_usable_name(UserName))
            xr_strcpy(UserName, sizeof(UserName), "Player");
        if (!is_usable_name(CompName))
            xr_strcpy(CompName, sizeof(CompName), "Computer");

#ifdef DEBUG
        Msg("UserName: %s", UserName);
        Msg("ComputerName: %s", CompName);
#endif

        Memory._initialize();

        Msg("\ncommand line %s\n", Params);
        _initialize_cpu();
        TaskScheduler = xr_make_unique<TaskManager>();
        TaskScheduler->SpawnThreads();
        // xrDebug::Initialize ();

        rtc_initialize();

        //. R_ASSERT (co_res==S_OK);
    }
    // VFS (CLocatorAPI + EFS_Utils) is owned by `vfs`: created on the first call, mounted when
    // `init_fs` is set. Flags (-build/-ebuild/-cache/-file_activity) are computed there too.
    if (const auto init_vfs = core::GetVfsHooks().init_fs)
    {
        if (0 == init_counter || init_fs)
            init_vfs(fs_fname, init_fs);
    }
    else
    {
        R_ASSERT2(!init_fs, "core: no VFS registered, call xray::vfs::RegisterCoreHooks() before Core.Initialize()");
    }
    init_counter++;
    xray::core::RecordFlightEvent(xray::core::FlightEventKind::EngineInit, _ApplicationName);
}

void xrCore::_destroy()
{
    --init_counter;
    if (0 == init_counter)
    {
        ZoneScoped;
        xray::core::RecordFlightEvent(xray::core::FlightEventKind::Shutdown, "xrCore::_destroy");
        if (const auto destroy_vfs = core::GetVfsHooks().destroy_fs)
            destroy_vfs();

        if (trained_model)
        {
            void* buffer = trained_model->buffer();
            xr_free(buffer);
            xr_delete(trained_model);
        }
        TaskScheduler = nullptr;
        xr_free(Params);
        Memory._destroy();
    }
}
