#include "stdafx.h"
#pragma hdrstop

#include <time.h>
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include "resource.h"
#include "core/log.h"
#include "VfsAccess.h"
#include "core/Text/StringConversion.hpp"
#include "core/Threading/Lock.hpp"

bool LogExecCB = true;
string_path log_file_name{};
bool no_log = true;
#ifdef CONFIG_PROFILE_LOCKS
Lock logCS(MUTEX_PROFILE_ID(log));
#else  // CONFIG_PROFILE_LOCKS
Lock logCS;
#endif // CONFIG_PROFILE_LOCKS
xr_vector<xr_string> LogFile;
LogCallback LogCB = nullptr;

bool ForceFlushLog = false;
IWriter* LogWriter = nullptr;

void FlushLog()
{
    if (no_log)
        return;

    ScopeLock scope{&logCS};
    if (LogWriter)
        LogWriter->flush();
}

void AddOne(pcstr split)
{
    ScopeLock scope{&logCS};

    OutputDebugString(split);
    OutputDebugString("\n");

    LogFile.push_back(split);

    // exec CallBack
    if (LogExecCB && LogCB)
        LogCB(split);

    if (LogWriter)
    {
        LogWriter->w_printf("%s\r\n", split);

        if (ForceFlushLog)
            FlushLog();
    }
}

void Log(pcstr s)
{
    int i, j;

    const u32 length = xr_strlen(s);
    pstr split = static_cast<pstr>(xr_alloca((length + 1) * sizeof(char)));
    for (i = 0, j = 0; s[i] != 0; i++)
    {
        if (s[i] == '\n')
        {
            split[j] = 0; // end of line
            if (split[0] == 0)
            {
                split[0] = ' ';
                split[1] = 0;
            }
            AddOne(split);
            j = 0;
        }
        else
        {
            split[j++] = s[i];
        }
    }
    split[j] = 0;
    AddOne(split);
}

void __cdecl Msg(pcstr format, ...)
{
    va_list mark;
    string2048 buf;
    va_start(mark, format);
    const int sz = std::vsnprintf(buf, sizeof(buf) - 1, format, mark);
    buf[sizeof(buf) - 1] = 0;
    va_end(mark);
    if (sz)
        Log(buf);
}

void Log(pcstr msg, pcstr dop)
{
    if (!dop)
    {
        Log(msg);
        return;
    }

    const u32 buffer_size = (xr_strlen(msg) + 1 + xr_strlen(dop) + 1) * sizeof(char);
    pstr buf = static_cast<pstr>(xr_alloca(buffer_size));
    strconcat(buffer_size, buf, msg, " ", dop);
    Log(buf);
}

void Log(pcstr msg, int dop)
{
    const u32 buffer_size = (xr_strlen(msg) + 1 + 11 + 1) * sizeof(char);
    pstr buf = static_cast<pstr>(xr_alloca(buffer_size));

    xr_sprintf(buf, buffer_size, "%s %i", msg, dop);
    Log(buf);
}

void Log(pcstr msg, unsigned int dop)
{
    const u32 buffer_size = (xr_strlen(msg) + 1 + 10 + 1) * sizeof(char);
    pstr buf = static_cast<pstr>(xr_alloca(buffer_size));

    xr_sprintf(buf, buffer_size, "%s %u", msg, dop);
    Log(buf);
}

void Log(pcstr msg, long dop)
{
    const u32 buffer_size = (xr_strlen(msg) + 1 + 64 + 1) * sizeof(char);
    pstr buf = static_cast<pstr>(xr_alloca(buffer_size));

    xr_sprintf(buf, buffer_size, "%s %li", msg, dop);
    Log(buf);
}

void Log(pcstr msg, unsigned long dop)
{
    const u32 buffer_size = (xr_strlen(msg) + 1 + 64 + 1) * sizeof(char);
    pstr buf = static_cast<pstr>(xr_alloca(buffer_size));

    xr_sprintf(buf, buffer_size, "%s %lu", msg, dop);
    Log(buf);
}

void Log(pcstr msg, long long dop)
{
    const u32 buffer_size = (xr_strlen(msg) + 1 + 64 + 1) * sizeof(char);
    pstr buf = static_cast<pstr>(xr_alloca(buffer_size));

    xr_sprintf(buf, buffer_size, "%s %lli", msg, dop);
    Log(buf);
}

void Log(pcstr msg, unsigned long long dop)
{
    const u32 buffer_size = (xr_strlen(msg) + 1 + 64 + 1) * sizeof(char);
    pstr buf = static_cast<pstr>(xr_alloca(buffer_size));

    xr_sprintf(buf, buffer_size, "%s %llu", msg, dop);
    Log(buf);
}

void Log(pcstr msg, float dop)
{
    // actually, float string representation should be no more, than 40 characters,
    // but we will count with slight overhead
    const u32 buffer_size = (xr_strlen(msg) + 1 + 64 + 1) * sizeof(char);
    pstr buf = static_cast<pstr>(xr_alloca(buffer_size));

    xr_sprintf(buf, buffer_size, "%s %f", msg, dop);
    Log(buf);
}

void Log(pcstr msg, const Fvector& dop)
{
    const u32 buffer_size = (xr_strlen(msg) + 2 + 3 * (64 + 1) + 1) * sizeof(char);
    pstr buf = static_cast<pstr>(xr_alloca(buffer_size));

    xr_sprintf(buf, buffer_size, "%s (%f,%f,%f)", msg, VPUSH(dop));
    Log(buf);
}

void Log(pcstr msg, const Fmatrix& dop)
{
    const u32 buffer_size = (xr_strlen(msg) + 2 + 4 * (4 * (64 + 1) + 1) + 1) * sizeof(char);
    pstr buf = static_cast<pstr>(xr_alloca(buffer_size));

    xr_sprintf(buf, buffer_size, "%s:\n%f,%f,%f,%f\n%f,%f,%f,%f\n%f,%f,%f,%f\n%f,%f,%f,%f\n", msg, dop.i.x, dop.i.y,
               dop.i.z, dop._14_, dop.j.x, dop.j.y, dop.j.z, dop._24_, dop.k.x, dop.k.y, dop.k.z, dop._34_, dop.c.x,
               dop.c.y, dop.c.z, dop._44_);
    Log(buf);
}

void LogWinErr(pcstr msg, long err_code)
{
    Msg("%s: %s", msg, xrDebug::ErrorToString(err_code));
}
LogCallback SetLogCB(const LogCallback& cb)
{
    ScopeLock scope{&logCS};
    const LogCallback result = LogCB;
    LogCB = cb;
    return (result);
}

pcstr log_name()
{
    return (log_file_name);
}

namespace
{
namespace stdfs = std::filesystem;

xr_string g_log_directory; // SetLogDirectory(); empty = `$logs$` via VFS hooks

// `-unique_logs` timestamp, see CreateLog(): "%d-%m-%y_%H-%M-%S".
bool IsLogTimestamp(std::string_view s)
{
    constexpr std::string_view mask = "00-00-00_00-00-00";
    if (s.size() != mask.size())
        return false;
    for (size_t i = 0; i < s.size(); ++i)
    {
        const bool ok = mask[i] == '0' ? std::isdigit(static_cast<unsigned char>(s[i])) != 0 : s[i] == mask[i];
        if (!ok)
            return false;
    }
    return true;
}

// VFS paths (`update_path`) use `\`; on POSIX std::filesystem treats it as a filename character.
// `/` is accepted by every platform, so normalize before handing the path to std::filesystem.
std::string ToGenericSeparators(std::string_view p)
{
    std::string out(p);
    std::replace(out.begin(), out.end(), '\\', '/');
    return out;
}
} // namespace

void SetLogDirectory(pcstr dir)
{
    g_log_directory = dir ? dir : "";
}

void RotateLogs(pcstr logDir, pcstr baseFileName, size_t maxKeep)
{
    if (!baseFileName || !baseFileName[0])
        return;
    if (maxKeep == 0)
        maxKeep = 1;

    std::error_code ec;
    const stdfs::path dir = (logDir && logDir[0]) ? stdfs::path(ToGenericSeparators(logDir)) : stdfs::path(".");
    if (!stdfs::is_directory(dir, ec))
        return;

    const std::string base = baseFileName;

    // Legacy single backup from the pre-#209 scheme.
    stdfs::remove(dir / (base + ".bkp"), ec);

    // 1. Numbered set: <base>.log, <base>.log.1 .. <base>.log.<maxKeep-1>.
    const auto numbered = [&](size_t n) { return dir / (n == 0 ? base + ".log" : base + ".log." + std::to_string(n)); };
    const size_t last = maxKeep - 1;
    stdfs::remove(numbered(last), ec);
    for (size_t n = last; n-- > 0;)
    {
        const stdfs::path from = numbered(n);
        if (stdfs::exists(from, ec))
            stdfs::rename(from, numbered(n + 1), ec);
    }

    // 2. Timestamped set: <base>_dd-mm-yy_HH-MM-SS.log, keep the newest maxKeep-1 by mtime.
    const std::string prefix = base + "_";
    constexpr std::string_view suffix = ".log";
    xr_vector<std::pair<stdfs::file_time_type, stdfs::path>> stamped;
    for (stdfs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
    {
        if (!it->is_regular_file(ec))
            continue;
        const std::string name = it->path().filename().string();
        if (name.size() <= prefix.size() + suffix.size() || name.compare(0, prefix.size(), prefix) != 0 ||
            name.compare(name.size() - suffix.size(), suffix.size(), suffix) != 0)
            continue;
        const std::string_view stamp(name.data() + prefix.size(), name.size() - prefix.size() - suffix.size());
        if (!IsLogTimestamp(stamp))
            continue; // e.g. another user whose name starts with ours: "openxray_foo_bar_<ts>.log"
        stamped.emplace_back(it->last_write_time(ec), it->path());
    }
    if (stamped.size() <= last)
        return;
    std::sort(stamped.begin(), stamped.end(),
              [](const auto& a, const auto& b)
              {
                  return a.first != b.first ? a.first > b.first : a.second > b.second; // newest first
              });
    for (size_t i = last; i < stamped.size(); ++i)
        stdfs::remove(stamped[i].second, ec);
}

void CreateLog(bool nl)
{
    ZoneScoped;
    {
        ScopeLock scope{&logCS};
        LogFile.reserve(1000);
    }

    no_log = nl;

    const bool unique_logs = strstr(Core.Params, "-unique_logs");

    string_path base_name;
    strconcat(base_name, Core.ApplicationName, "_", Core.UserName);

    if (unique_logs)
    {
        string32 TimeBuf;
        using namespace std::chrono;
        const auto now = system_clock::now();
        const auto time = system_clock::to_time_t(now);
        std::strftime(TimeBuf, sizeof(TimeBuf), "%d-%m-%y_%H-%M-%S", std::localtime(&time));
        strconcat(log_file_name, base_name, "_", TimeBuf, ".log");
    }
    else
    {
        strconcat(log_file_name, base_name, ".log");
    }

    const core::VfsHooks& hooks = core::GetVfsHooks();
    if (!g_log_directory.empty())
    {
        xr_string vfs_dir = hooks.from_posix_path ? hooks.from_posix_path(g_log_directory.c_str()) : g_log_directory;
        if (!vfs_dir.empty() && vfs_dir.back() != '/' && vfs_dir.back() != '\\')
            vfs_dir.push_back(hooks.from_posix_path ? '\\' : '/');
        string_path full_name;
        strconcat(full_name, vfs_dir.c_str(), log_file_name);
        xr_strcpy(log_file_name, full_name);
    }
    else if (hooks.update_path)
    {
        // Only rewritten when the `$logs$` alias exists (former `FS.path_exist("$logs$")` check).
        core::vfs_access::update_path(log_file_name, "$logs$", log_file_name, false);
    }

    if (no_log)
        return;

    if (!hooks.w_open)
        return; // no VFS registered (standalone `core`): keep the log in memory, do not touch files on disk

    {
#if defined(XR_PLATFORM_POSIX)
        const xr_string base_name_utf8 = StringToUTF8(base_name, Cp1251Locale());
        xr_string log_dir_utf8;
        if (!g_log_directory.empty())
        {
            log_dir_utf8 = g_log_directory;
        }
        else
        {
            const stdfs::path log_path(ToGenericSeparators(log_file_name));
            const std::string log_dir_vfs =
                log_path.has_parent_path() ? log_path.parent_path().string() : std::string(".");
            log_dir_utf8 = hooks.to_posix_path ? hooks.to_posix_path(log_dir_vfs.c_str())
                                               : StringToUTF8(log_dir_vfs.c_str(), Cp1251Locale());
        }
        RotateLogs(log_dir_utf8.c_str(), base_name_utf8.c_str());
#else
        std::string log_dir;
        if (!g_log_directory.empty())
        {
            log_dir.assign(g_log_directory.data(), g_log_directory.size());
        }
        else
        {
            const stdfs::path log_path(ToGenericSeparators(log_file_name));
            log_dir = log_path.has_parent_path() ? log_path.parent_path().string() : std::string(".");
        }
        RotateLogs(log_dir.c_str(), base_name);
#endif
    }

    if (const auto w = core::vfs_access::w_open(log_file_name))
    {
        // Replay the in-memory backlog and publish the writer atomically w.r.t. AddOne() (logCS is recursive).
        ScopeLock scope{&logCS};
        for (const xr_string& line : LogFile)
            w->w_printf("%s\r\n", line.c_str());
        w->flush();
        LogWriter = w;
    }

    if (strstr(Core.Params, "-force_flushlog"))
        ForceFlushLog = true;
}

void CloseLog(void)
{
    ZoneScoped;
    FlushLog();

    ScopeLock scope{&logCS};
    if (LogWriter)
        core::vfs_access::w_close(LogWriter);

    LogFile.clear();
}
