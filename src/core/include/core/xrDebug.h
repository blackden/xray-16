#pragma once
#include "core/xr_types.h"
#include "xrCommon/xr_string.h"
#include "xrCommon/xr_vector.h"
#include "core/Threading/Lock.hpp"

#include <string>
#if defined(XR_PLATFORM_LINUX) || defined(XR_PLATFORM_APPLE)
#include <cstdio>
#endif

enum class AssertionResult : int
{
    undefined = -1,
    ignore,
    tryAgain,
    abort,
    ok
};

class ErrorLocation
{
public:
    const char* File = nullptr;
    int Line = -1;
    const char* Function = nullptr;

    ErrorLocation(const char* file, int line, const char* function)
    {
        File = file;
        Line = line;
        Function = function;
    }

    ErrorLocation(const ErrorLocation& rhs) : ErrorLocation(rhs.File, rhs.Line, rhs.Function) {}

    ErrorLocation& operator=(const ErrorLocation& rhs)
    {
        File = rhs.File;
        Line = rhs.Line;
        Function = rhs.Function;
        return *this;
    }
};

class XR_NOVTABLE IWindowHandler
{
public:
    virtual ~IWindowHandler() = 0;
    virtual void* GetApplicationWindowHandle() const = 0;
    // Opaque backend window (L1 `platform` owns the type); parent of error dialogs.
    virtual void* GetApplicationWindow() = 0;
    virtual void OnErrorDialog(bool beforeDialog) = 0;
    virtual void OnFatalError() = 0;
};

inline IWindowHandler::~IWindowHandler() = default;

class XR_NOVTABLE IUserConfigHandler
{
public:
    virtual ~IUserConfigHandler() = 0;
    virtual pcstr GetUserConfigFileName() = 0;
};

inline IUserConfigHandler::~IUserConfigHandler() = default;

class xrDebug
{
public:
    using OutOfMemoryCallbackFunc = void (*)();
    using UnhandledExceptionFilter = LONG(WINAPI*)(EXCEPTION_POINTERS* exPtrs);

private:
    static IWindowHandler* windowHandler;
    static IUserConfigHandler* userConfigHandler;
    static UnhandledExceptionFilter PrevFilter;
    static OutOfMemoryCallbackFunc OutOfMemoryCallback;
    static string_path BugReportFile;
    static string_path LogsDirectory;
    static string_path ReportsDirectory;
    static bool ErrorAfterDialog;
    static bool ShowErrorMessage;

public:
    xrDebug() = delete;
    static void Initialize(pcstr commandLine);
    static void Finalize();
    static void OnThreadSpawn();
    static void OnThreadExit();

    // Main-thread hang watchdog (M3.7 #39; #63, #75). POSIX; no-op elsewhere.
    // SetMainThread(): on the main thread, before StartWatchdog() (Initialize() calls it).
    // Heartbeat(): once per main-loop tick and between shutdown phases; lock-free, any thread.
    // StartWatchdog(timeoutSec): 0 = disabled; a second call while running is ignored. When the
    // heartbeat stops for `timeoutSec`, the watchdog logs to stderr, sends SIGUSR1 to the main
    // thread (installed with `sa_flags = 0`, so a blocking syscall there returns EINTR) and, if
    // the heartbeat still does not move within a short grace period, calls _exit(128 + SIGKILL).
    // StopWatchdog(): joins the watchdog thread; Finalize() calls it.
    static void SetMainThread();
    static void Heartbeat();
    static void StartWatchdog(u32 timeoutSec);
    static void StopWatchdog();
    // Filled by `vfs` from `$logs$` / `$app_data_root$\reports` before OnFilesystemInitialized()
    // (M2.2 #24: `core` does not resolve path aliases itself). Empty = unknown.
    static void SetLogsDirectory(pcstr path);
    static void SetReportsDirectory(pcstr path);
    static void OnFilesystemInitialized();

    static bool DebuggerIsPresent();
    static bool ProcessingFailure() { return failLock.IsLocked(); }

    static IWindowHandler* GetWindowHandler() { return windowHandler; }
    static void SetWindowHandler(IWindowHandler* handler) { windowHandler = handler; }
    static IUserConfigHandler* GetUserConfigHandler() { return userConfigHandler; }
    static void SetUserConfigHandler(IUserConfigHandler* handler) { userConfigHandler = handler; }
    static OutOfMemoryCallbackFunc GetOutOfMemoryCallback() { return OutOfMemoryCallback; }
    static void SetOutOfMemoryCallback(OutOfMemoryCallbackFunc cb) { OutOfMemoryCallback = cb; }
    static bool WouldShowErrorMessage() { return ShowErrorMessage; }
    static pcstr ErrorToString(long code);
    static void SetBugReportFile(const char* fileName);
    static void GatherInfo(char* assertionInfo, size_t bufferSize, const ErrorLocation& loc, const char* expr,
                           const char* desc, const char* arg1 = nullptr, const char* arg2 = nullptr);
    static void Fatal(const ErrorLocation& loc, const char* format, ...);
    static AssertionResult Fail(bool& ignoreAlways, const ErrorLocation& loc, const char* expr, long hresult,
                                const char* arg1 = nullptr, const char* arg2 = nullptr);
    static AssertionResult Fail(bool& ignoreAlways, const ErrorLocation& loc, const char* expr,
                                const char* desc = "assertion failed", const char* arg1 = nullptr,
                                const char* arg2 = nullptr);
    static AssertionResult Fail(bool& ignoreAlways, const ErrorLocation& loc, const char* expr, const std::string& desc,
                                const char* arg1 = nullptr, const char* arg2 = nullptr);
    [[noreturn]]
    static void DoExit(const std::string& message);

    static AssertionResult ShowMessage(pcstr title, pcstr message, bool simpleMode = true);

    static void LogStackTrace(const char* header);

private:
    static Lock failLock;

    static void FormatLastError(char* buffer, const size_t& bufferSize);
    static void SetupExceptionHandler();
    static LONG WINAPI UnhandledFilter(EXCEPTION_POINTERS* exPtrs);
    static void WINAPI PreErrorHandler(INT_PTR);
};

// forward declaration
// Definition is in xrCore/_std_extensions.h
inline int __cdecl xr_sprintf(pstr destination, size_t const buffer_size, pcstr format_string, ...);

// for debug purposes only
template <typename... Args> std::string make_string(cpcstr format, Args... args)
{
    string4096 log;
    xr_sprintf(log, std::size(log), format, std::forward<Args>(args)...);
    return log;
}

#include "core/xrDebug_macros.h"
