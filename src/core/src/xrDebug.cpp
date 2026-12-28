#include "stdafx.h"
#pragma hdrstop

#include "core/xrDebug.h"
#include "core/Debug/FlightRecorder.h"
#include "core/Debug/StackTrace.h"
#include "core/os_clipboard.h"
#include "core/log.h"
#include "core/Threading/ScopeLock.hpp"
#include "core/Threading/ThreadUtil.h"

#include "core/PlatformHooks.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <csignal>
#include <cstring>
#include <mutex>
#include <thread>

#if defined(XR_PLATFORM_POSIX)
#include <pthread.h>
#include <unistd.h>
#endif

#if defined(XR_PLATFORM_LINUX)
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#elif defined(XR_PLATFORM_APPLE)
#include <sys/sysctl.h>
#endif

AssertionResult xrDebug::ShowMessage(pcstr title, pcstr message, bool simpleMode)
{
    // Dialog is drawn by L1 `platform` (core::PlatformHooks, M2.4 #26). Headless: stderr only.
    if (const auto show = core::GetPlatformHooks().show_message)
        return show(title, message, simpleMode, windowHandler ? windowHandler->GetApplicationWindow() : nullptr);

    std::fprintf(stderr, "%s: %s\n", title, message);
    return simpleMode ? AssertionResult::ok : AssertionResult::undefined;
}

IWindowHandler* xrDebug::windowHandler = nullptr;
IUserConfigHandler* xrDebug::userConfigHandler = nullptr;
xrDebug::UnhandledExceptionFilter xrDebug::PrevFilter = nullptr;
xrDebug::OutOfMemoryCallbackFunc xrDebug::OutOfMemoryCallback = nullptr;
string_path xrDebug::BugReportFile;
string_path xrDebug::LogsDirectory{};
string_path xrDebug::ReportsDirectory{};
bool xrDebug::ErrorAfterDialog = false;
bool xrDebug::ShowErrorMessage = true;

#ifdef PROFILE_CRITICAL_SECTIONS
Lock xrDebug::failLock(MUTEX_PROFILE_ID(xrDebug::Backend));
#else
Lock xrDebug::failLock;
#endif

void xrDebug::SetBugReportFile(const char* fileName)
{
    xr_strcpy(BugReportFile, fileName);
}

void xrDebug::LogStackTrace(const char* header)
{
    xr_vector<xr_string> stackTrace = BuildStackTrace();
    Msg("%s", header);
    for (const auto& frame : stackTrace)
    {
        Msg("%s", frame.c_str());
    }
}

namespace
{
#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 3, 4)))
#endif
void AppendFormatted(char*& cursor, const char* end, const char* fmt, ...) noexcept
{
    if (!cursor || cursor >= end)
        return;
    const size_t remaining = static_cast<size_t>(end - cursor);
    va_list args;
    va_start(args, fmt);
    const int written = std::vsnprintf(cursor, remaining, fmt, args);
    va_end(args);
    if (written <= 0)
        return;
    const size_t step = std::min(static_cast<size_t>(written), remaining - 1);
    cursor += step;
}

template <size_t N> void SafeAppend(char (&dest)[N], const char* src) noexcept
{
    if (!src || !src[0])
        return;
    const size_t cur = strnlen(dest, N);
    if (cur >= N - 1)
        return;
    const size_t avail = N - 1 - cur;
    const size_t srcLen = std::strlen(src);
    const size_t toCopy = std::min(srcLen, avail);
    std::memcpy(dest + cur, src, toCopy);
    dest[cur + toCopy] = '\0';
}
} // namespace

void xrDebug::GatherInfo(char* assertionInfo, size_t bufferSize, const ErrorLocation& loc, const char* expr,
                         const char* desc, const char* arg1, const char* arg2)
{
    if (!assertionInfo || bufferSize == 0)
        return;

    assertionInfo[0] = '\0';
    char* buffer = assertionInfo;
    if (!expr)
        expr = "<no expression>";
    if (!desc)
        desc = "<no description>";
    pcstr func = loc.Function ? loc.Function : "<unknown>";
    pcstr file = loc.File ? loc.File : "<unknown>";
    const bool extendedDesc = std::strchr(desc, '\n') != nullptr;
    pcstr prefix = "[error] ";

    // Reserve >= 512 bytes of headroom for subsequent appends in Fail()/xr_terminate()
    // so POSIX strcat_s cannot hit ERANGE and clear assertionInfo[0] = '\0'.
    constexpr size_t kHeadroom = 512;
    const size_t usableSize = (bufferSize > kHeadroom) ? (bufferSize - kHeadroom) : bufferSize;
    const char* const oneAboveBuffer = assertionInfo + usableSize;

    AppendFormatted(buffer, oneAboveBuffer, "\nFATAL ERROR\n\n");
    AppendFormatted(buffer, oneAboveBuffer, "%sExpression    : %s\n", prefix, expr);
    AppendFormatted(buffer, oneAboveBuffer, "%sFunction      : %s\n", prefix, func);
    AppendFormatted(buffer, oneAboveBuffer, "%sFile          : %s\n", prefix, file);
    AppendFormatted(buffer, oneAboveBuffer, "%sLine          : %d\n", prefix, loc.Line);
    if (extendedDesc)
    {
        AppendFormatted(buffer, oneAboveBuffer, "\n%s\n", desc);
        if (arg1)
        {
            AppendFormatted(buffer, oneAboveBuffer, "%s\n", arg1);
            if (arg2)
                AppendFormatted(buffer, oneAboveBuffer, "%s\n", arg2);
        }
    }
    else
    {
        AppendFormatted(buffer, oneAboveBuffer, "%sDescription   : %s\n", prefix, desc);
        if (arg1)
        {
            if (arg2)
            {
                AppendFormatted(buffer, oneAboveBuffer, "%sArgument 0    : %s\n", prefix, arg1);
                AppendFormatted(buffer, oneAboveBuffer, "%sArgument 1    : %s\n", prefix, arg2);
            }
            else
                AppendFormatted(buffer, oneAboveBuffer, "%sArguments     : %s\n", prefix, arg1);
        }
    }
    AppendFormatted(buffer, oneAboveBuffer, "\n");

    Log(assertionInfo);
    FlushLog();

    buffer = assertionInfo;
    assertionInfo[0] = '\0';

    Log("stack trace:\n");
    AppendFormatted(buffer, oneAboveBuffer, "stack trace:\n\n");

    xr_vector<xr_string> stackTrace = BuildStackTrace();
    for (size_t i = 2; i < stackTrace.size(); i++)
    {
        Log(stackTrace[i].c_str());
        AppendFormatted(buffer, oneAboveBuffer, "%s\n", stackTrace[i].c_str());
    }

    char frDump[6144]{};
    const size_t frBytes = xray::core::DumpFlightRecorder(frDump, sizeof(frDump));
    Log("--- Flight Recorder (last 64 events) ---");
    if (frBytes > 0)
    {
        AppendFormatted(buffer, oneAboveBuffer, "\n--- Flight Recorder ---\n%s", frDump);

        char* lineStart = frDump;
        while (*lineStart != '\0')
        {
            char* nl = std::strchr(lineStart, '\n');
            if (nl)
                *nl = '\0';
            if (lineStart[0] != '\0')
                Log(lineStart);
            if (!nl)
                break;
            lineStart = nl + 1;
        }
    }

    FlushLog();
    os_clipboard::copy_to_clipboard(assertionInfo);
}

void xrDebug::Fatal(const ErrorLocation& loc, const char* format, ...)
{
    string1024 desc;
    va_list args;
    va_start(args, format);
    vsnprintf(desc, sizeof(desc), format, args);
    va_end(args);
    bool ignoreAlways = true;
    Fail(ignoreAlways, loc, nullptr, "fatal error", desc);
}

AssertionResult xrDebug::Fail(bool& ignoreAlways, const ErrorLocation& loc, const char* expr, long hresult,
                              const char* arg1, const char* arg2)
{
    return Fail(ignoreAlways, loc, expr, xrDebug::ErrorToString(hresult), arg1, arg2);
}

AssertionResult xrDebug::Fail(bool& ignoreAlways, const ErrorLocation& loc, const char* expr, const char* desc,
                              const char* arg1, const char* arg2)
{
    ScopeLock lock(&failLock);

    if (windowHandler)
        windowHandler->OnErrorDialog(
            true); // Call it only after locking so that multiple threads won't call this function simultaneously.

    ErrorAfterDialog = true;
    string4096 assertionInfo;
    GatherInfo(assertionInfo, sizeof(assertionInfo), loc, expr, desc, arg1, arg2);

    if (ShowErrorMessage)
    {
        SafeAppend(assertionInfo, "\r\n"
                                  "Press CANCEL to abort execution\r\n"
                                  "Press TRY AGAIN to continue execution\r\n"
                                  "Press CONTINUE to continue execution and ignore all the errors of this type\r\n"
                                  "\r\n");
    }

    FlushLog();

    bool resetFullscreen = false;
    AssertionResult result = AssertionResult::abort;
    if (Core.PluginMode)
        /*result =*/ShowMessage("X-Ray error", assertionInfo); // Do not assign 'result'
    else
    {
        if (ShowErrorMessage)
            result = ShowMessage("Fatal error", assertionInfo, false);

        switch (result)
        {
        case AssertionResult::tryAgain:
            ErrorAfterDialog = false;
            resetFullscreen = windowHandler != nullptr;
            break;

        case AssertionResult::ignore:
            ErrorAfterDialog = false;
            ignoreAlways = true;
            resetFullscreen = windowHandler != nullptr;
            break;

        case AssertionResult::undefined:
            SafeAppend(assertionInfo, core::PlatformLastError());
            [[fallthrough]];
        case AssertionResult::abort:
            [[fallthrough]];
        default:
#ifdef USE_BUG_TRAP
            BT_SetUserMessage(assertionInfo);
#endif
            // Without an attached debugger, DEBUG_BREAK raises SIGTRAP and leaves macOS apps
            // suspended in TX state; tear down cleanly and exit(1) instead.
            if (!DebuggerIsPresent())
            {
                if (windowHandler)
                    windowHandler->OnFatalError();
                FlushLog();
                StopWatchdog();
                _exit(1);
            }
            DEBUG_BREAK;
        } // switch (result)
    }

    if (resetFullscreen)
        windowHandler->OnErrorDialog(
            false); // Call it only before unlocking so that multiple threads won't call this function simultaneously.

    return result;
}

AssertionResult xrDebug::Fail(bool& ignoreAlways, const ErrorLocation& loc, const char* expr, const std::string& desc,
                              const char* arg1, const char* arg2)
{
    return Fail(ignoreAlways, loc, expr, desc.c_str(), arg1, arg2);
}

[[noreturn]]
void xrDebug::DoExit(const std::string& message)
{
    ScopeLock lock(&failLock);

    if (windowHandler)
        windowHandler->OnErrorDialog(true);

    if (ShowErrorMessage)
    {
        FlushLog();
        const auto result = ShowMessage(Core.ApplicationName, message.c_str(), false);
        if (result != AssertionResult::abort && DebuggerIsPresent())
            DEBUG_BREAK;
    }
    else
    {
        // Silent mode (-silent_error_mode / MASTER_GOLD): no modal dialog, log the reason instead.
        Msg("! %s", message.c_str());
        FlushLog();
    }

    if (windowHandler)
        windowHandler->OnFatalError();

    StopWatchdog();
    exit(1);
    // if you're under debugger, you can jump here manually
    if (windowHandler)
        windowHandler->OnErrorDialog(false);
}

pcstr xrDebug::ErrorToString(long code)
{
    const char* result = nullptr;
    return result;
}

int out_of_memory_handler(size_t size)
{
    xrDebug::OutOfMemoryCallbackFunc cb = xrDebug::GetOutOfMemoryCallback();
    if (cb)
        cb();
    else
    {
        Memory.mem_compact();
        const size_t processHeap = Memory.mem_usage();
        Msg("* [x-ray]: process heap[%zu K]", processHeap / 1024);
        if (g_pStringContainer)
        {
            const auto [ecoStringsBytes, ecoStringsCount] = g_pStringContainer->stat_economy();
            Msg("* [x-ray]: shared strings: memory[%ld K], count[%lu]", ecoStringsBytes / 1024, ecoStringsCount);
        }
        if (g_pSharedMemoryContainer)
        {
            const size_t ecoSmem = g_pSharedMemoryContainer->stat_economy();
            Msg("* [x-ray]: shared memory[%ld K]", ecoSmem);
        }
    }
    xrDebug::Fatal(DEBUG_INFO, "Out of memory. Memory request: %zu K", size / 1024);
    return 1;
}

extern pcstr log_name();

void WINAPI xrDebug::PreErrorHandler(INT_PTR) {}

void xrDebug::SetupExceptionHandler() {}

void xrDebug::SetLogsDirectory(pcstr path)
{
    xr_strcpy(LogsDirectory, path ? path : "");
}

void xrDebug::SetReportsDirectory(pcstr path)
{
    xr_strcpy(ReportsDirectory, path ? path : "");
}

void xrDebug::OnFilesystemInitialized()
{
#ifdef USE_BUG_TRAP
    string_path path{};
    xr_strcpy(path, LogsDirectory);
    if (!path[0] || path[0] != _DELIMITER && path[1] != ':') // relative path
    {
        string_path currentDir;
        _getcwd(currentDir, sizeof(currentDir));
        string_path relDir;
        xr_strcpy(relDir, path);
        strconcat(path, currentDir, DELIMITER, relDir);
    }
    xr_strcat(path, log_name());
    BT_AddLogFile(path);

    if (ReportsDirectory[0])
    {
        BT_SetReportFilePath(ReportsDirectory);
    }
#endif
}

// Read-only probe. The former `ptrace(PTRACE_TRACEME)` check made the parent process (shell,
// ctest, `timeout`) the tracer for good (a tracee cannot PTRACE_DETACH itself): every later signal,
// e.g. SIGCHLD from std::system, then stopped the process, and no real debugger could attach.
// Called from the crash / assert path: plain syscalls and a stack buffer, no heap allocation.
bool xrDebug::DebuggerIsPresent()
{
#if defined(XR_PLATFORM_LINUX)
    const int fd = ::open("/proc/self/status", O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return false;
    // TracerPid is within the first ~10 lines (well under 1 KiB); the rest of the file is not needed.
    char buffer[2048];
    size_t used = 0;
    while (used < sizeof(buffer) - 1)
    {
        const ssize_t got = ::read(fd, buffer + used, sizeof(buffer) - 1 - used);
        if (got < 0 && errno == EINTR)
            continue;
        if (got <= 0)
            break;
        used += static_cast<size_t>(got);
    }
    ::close(fd);
    buffer[used] = '\0';

    static constexpr char key[] = "\nTracerPid:"; // never the first line ("Name:" is)
    const char* found = std::strstr(buffer, key);
    if (!found)
        return false;
    return std::strtol(found + sizeof(key) - 1, nullptr, 10) != 0;
#elif defined(XR_PLATFORM_APPLE)
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, getpid()};
    kinfo_proc info{};
    size_t size = sizeof(info);
    if (sysctl(mib, 4, &info, &size, nullptr, 0) != 0)
        return false;
    return (info.kp_proc.p_flag & P_TRACED) != 0;
#else
    return false;
#endif
}

void xrDebug::FormatLastError(char* buffer, const size_t& bufferSize) {}

LONG WINAPI xrDebug::UnhandledFilter(EXCEPTION_POINTERS* exPtrs)
{
    return 0;
}

#ifndef USE_BUG_TRAP
[[noreturn]]
void xr_terminate()
{
    // ScopeLock lock(&failLock);

    string4096 assertionInfo;
    xrDebug::GatherInfo(assertionInfo, sizeof(assertionInfo), DEBUG_INFO, nullptr,
                        "Unexpected application termination");
    if (xrDebug::WouldShowErrorMessage())
    {
        SafeAppend(assertionInfo, "Press OK to abort execution\r\n");
        xrDebug::ShowMessage("Fatal Error", assertionInfo);
    }
    exit(-1);
}
#endif // USE_BUG_TRAP

static void handler_base(const char* reason)
{
    bool ignoreAlways = false;
    xrDebug::Fail(ignoreAlways, DEBUG_INFO, nullptr, reason, nullptr, nullptr);
}

#ifndef __SANITIZE_ADDRESS__
namespace
{
std::atomic_flag s_crash_in_progress{};

void WriteStderrAll(const char* buf, size_t len) noexcept
{
#if defined(XR_PLATFORM_POSIX)
    size_t offset = 0;
    while (offset < len)
    {
        const ssize_t n = ::write(STDERR_FILENO, buf + offset, len - offset);
        if (n > 0)
        {
            offset += static_cast<size_t>(n);
            continue;
        }
        if (n < 0 && errno == EINTR)
            continue;
        break;
    }
#else
    (void)buf;
    (void)len;
#endif
}

void crash_signal_handler(int sig, const char* reason)
{
    std::signal(sig, SIG_DFL);
    if (s_crash_in_progress.test_and_set(std::memory_order_acq_rel))
    {
        std::raise(sig);
        _exit(128 + sig);
    }

    static constexpr char header[] = "\n=== Crash Flight Recorder (last 64 events) ===\n";
    WriteStderrAll(header, sizeof(header) - 1);
    char dump[6144];
    const size_t n = xray::core::DumpFlightRecorder(dump, sizeof(dump));
    if (n > 0)
        WriteStderrAll(dump, n);
    static constexpr char footer[] = "=== End Flight Recorder ===\n";
    WriteStderrAll(footer, sizeof(footer) - 1);

    handler_base(reason);
    s_crash_in_progress.clear(std::memory_order_release);
}
} // namespace
#endif // !__SANITIZE_ADDRESS__

void xrDebug::OnThreadSpawn()
{
#ifndef __SANITIZE_ADDRESS__
    std::signal(SIGINT, nullptr);
    std::signal(SIGILL, +[](int signal) { crash_signal_handler(signal, "illegal instruction"); });
    std::signal(SIGFPE, +[](int signal) { crash_signal_handler(signal, "floating point error"); });
    std::signal(SIGSEGV, +[](int signal) { crash_signal_handler(signal, "segmentation fault"); });
    std::signal(SIGABRT, +[](int signal) { crash_signal_handler(signal, "application is aborting"); });
    // In silent mode an external SIGTERM (e.g. autotest timeout) must terminate the process
    // normally instead of going through xrDebug::Fail (which traps when no dialog is shown).
    if (ShowErrorMessage)
        std::signal(SIGTERM, +[](int signal) { handler_base("termination with exit code 3"); });
    else
        std::signal(SIGTERM, SIG_DFL);

#ifdef USE_BUG_TRAP
    BT_SetTerminate();
#else
    std::set_terminate(xr_terminate);
#endif
#endif
}

void xrDebug::OnThreadExit()
{
#ifndef __SANITIZE_ADDRESS__
    std::signal(SIGINT, nullptr);
    std::signal(SIGILL, nullptr);
    std::signal(SIGFPE, nullptr);
    std::signal(SIGSEGV, nullptr);
    std::signal(SIGABRT, nullptr);
    std::signal(SIGTERM, nullptr);
    std::set_terminate(nullptr);

#endif
}

namespace
{
// Main-thread hang watchdog state. The heartbeat is a counter: only "did it move" matters.
std::atomic<u64> s_heartbeat{0};

#if defined(XR_PLATFORM_POSIX)
pthread_t s_mainThread{};
std::atomic<bool> s_mainThreadSet{false};

// SIGUSR1 only interrupts the main thread's blocking syscall (EINTR); async-signal-safe.
void WatchdogWakeHandler(int)
{
    const int savedErrno = errno;
    static const char msg[] = "==> WATCHDOG: SIGUSR1 delivered to the main thread\n";
    [[maybe_unused]] const auto written = ::write(STDERR_FILENO, msg, sizeof(msg) - 1);
    errno = savedErrno;
}

void WatchdogWrite(const char* msg, size_t size)
{
    [[maybe_unused]] const auto written = ::write(STDERR_FILENO, msg, size);
}

constexpr auto WATCHDOG_GRACE = std::chrono::seconds(2);
#endif

struct WatchdogState
{
    std::mutex lifecycleMutex;
    std::mutex wakeMutex;
    std::condition_variable wakeCv;
    bool stop = false; // guarded by wakeMutex
    std::thread thread;

    ~WatchdogState() { Stop(); }

#if defined(XR_PLATFORM_POSIX)
    void Start(u32 timeoutSec);
    bool Wait(std::chrono::steady_clock::duration duration);
#endif
    void Stop();
};

WatchdogState s_watchdog;

#if defined(XR_PLATFORM_POSIX)
// Returns true when stopped while waiting.
bool WatchdogState::Wait(std::chrono::steady_clock::duration duration)
{
    std::unique_lock lock(wakeMutex);
    return wakeCv.wait_for(lock, duration, [this] { return stop; });
}

void WatchdogLoop(u32 timeoutSec)
{
    using clock = std::chrono::steady_clock;
    const auto timeout = std::chrono::seconds(timeoutSec);
    const auto poll = std::min<clock::duration>(timeout, std::chrono::seconds(1));
    u64 lastSeen = s_heartbeat.load(std::memory_order_relaxed);
    auto lastSeenAt = clock::now();

    while (!s_watchdog.Wait(poll))
    {
        const u64 current = s_heartbeat.load(std::memory_order_relaxed);
        const auto now = clock::now();
        if (current != lastSeen)
        {
            lastSeen = current;
            lastSeenAt = now;
            continue;
        }
        if (now - lastSeenAt < timeout)
            continue;

        static const char stalled[] = "==> WATCHDOG: main thread stalled, waking it with SIGUSR1\n";
        WatchdogWrite(stalled, sizeof(stalled) - 1);
        if (s_mainThreadSet.load(std::memory_order_acquire))
            pthread_kill(s_mainThread, SIGUSR1);

        if (s_watchdog.Wait(WATCHDOG_GRACE))
            return;
        if (s_heartbeat.load(std::memory_order_relaxed) != lastSeen)
        {
            // The main thread recovered: keep watching.
            lastSeen = s_heartbeat.load(std::memory_order_relaxed);
            lastSeenAt = clock::now();
            continue;
        }
        static const char killed[] = "==> WATCHDOG: main thread still stalled, exiting\n";
        WatchdogWrite(killed, sizeof(killed) - 1);
        _exit(128 + SIGKILL);
    }
}

void WatchdogState::Start(u32 timeoutSec)
{
    if (timeoutSec == 0)
        return;
    std::lock_guard lifecycleLock(lifecycleMutex);
    if (thread.joinable())
        return;
    {
        std::lock_guard wakeLock(wakeMutex);
        stop = false;
    }
    xrDebug::Heartbeat();
    thread = std::thread(
        [timeoutSec]
        {
            Threading::SetCurrentThreadName("watchdog");
            WatchdogLoop(timeoutSec);
        });
    Msg("* WATCHDOG: main thread hang timeout %u s", timeoutSec);
}
#endif

void WatchdogState::Stop()
{
    std::lock_guard lifecycleLock(lifecycleMutex);
    if (!thread.joinable())
        return;
    {
        std::lock_guard wakeLock(wakeMutex);
        stop = true;
    }
    wakeCv.notify_all();
    if (thread.get_id() == std::this_thread::get_id())
    {
        thread.detach();
        return;
    }
    thread.join();
}
} // namespace

void xrDebug::SetMainThread()
{
#if defined(XR_PLATFORM_POSIX)
    s_mainThread = pthread_self();
    s_mainThreadSet.store(true, std::memory_order_release);

    struct sigaction action{};
    action.sa_handler = &WatchdogWakeHandler;
    sigemptyset(&action.sa_mask);
    action.sa_flags = 0; // no SA_RESTART: interrupted syscalls return EINTR
    sigaction(SIGUSR1, &action, nullptr);
#endif
}

void xrDebug::Heartbeat()
{
    s_heartbeat.fetch_add(1, std::memory_order_relaxed);
}

void xrDebug::StartWatchdog(u32 timeoutSec)
{
#if defined(XR_PLATFORM_POSIX)
    s_watchdog.Start(timeoutSec);
#else
    (void)timeoutSec;
#endif
}

void xrDebug::StopWatchdog()
{
    s_watchdog.Stop();
}

void xrDebug::Initialize(pcstr commandLine)
{
    ZoneScoped;
    SetMainThread();
    *BugReportFile = 0;
    // Must precede OnThreadSpawn(): it decides the SIGTERM disposition from ShowErrorMessage.
    if (commandLine && strstr(commandLine, "-silent_error_mode"))
        ShowErrorMessage = false;
    OnThreadSpawn();
    SetupExceptionHandler();
    // exception handler to all "unhandled" exceptions
#ifdef MASTER_GOLD
    ShowErrorMessage = commandLine ? !!strstr(commandLine, "-show_error_window") : false;
#endif
}

void xrDebug::Finalize()
{
    StopWatchdog();
    OnThreadExit();
#ifdef MASTER_GOLD
    ShowErrorMessage = false;
#endif
}
