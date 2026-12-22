#pragma once
#ifndef logH
#define logH
#include "xrCommon/xr_vector.h"
#include "xrCommon/xr_string.h"

// fwd. decl.
template <class T> struct _vector3;
typedef _vector3<float> Fvector;
struct Fmatrix;

#define VPUSH(a) ((a).x), ((a).y), ((a).z)

void __cdecl Msg(pcstr format, ...);

void Log(pcstr msg);
void Log(pcstr msg, pcstr dop);
void Log(pcstr msg, int dop);
void Log(pcstr msg, unsigned int dop);
void Log(pcstr msg, long dop);
void Log(pcstr msg, unsigned long dop);
void Log(pcstr msg, long long dop);
void Log(pcstr msg, unsigned long long dop);
void Log(pcstr msg, float dop);
void Log(pcstr msg, const Fvector& dop);
void Log(pcstr msg, const Fmatrix& dop);

void LogWinErr(pcstr msg, long err_code);

struct LogCallback
{
    typedef void (*Func)(void* context, const char* s);
    Func Log;
    void* Context;

    LogCallback() : Log(nullptr), Context(nullptr) {}
    LogCallback(std::nullptr_t) : Log(nullptr), Context(nullptr) {}
    LogCallback(Func log, void* ctx) : Log(log), Context(ctx) {}
    void operator()(const char* s) { Log(Context, s); }
    operator bool() const { return !!Log; }
};

LogCallback SetLogCB(const LogCallback& cb);

// Log rotation (#209). Pure std::filesystem, no VFS: safe to call from standalone `core` tests.
// In `logDir`, for base name `<base>` (e.g. "openxray_user", without extension):
//  - numbered set: deletes `<base>.log.<maxKeep-1>`, shifts `<base>.log.N` -> `.log.N+1`, then
//    `<base>.log` -> `<base>.log.1`; removes the legacy `<base>.bkp`;
//  - timestamped set (`-unique_logs`): deletes the oldest `<base>_dd-mm-yy_HH-MM-SS.log` files so
//    that at most `maxKeep - 1` remain.
// Either way at most `maxKeep` logs per set exist once the caller opens the new log.
// `maxKeep == 0` is treated as 1 (only the new log). Filesystem errors are ignored.
void RotateLogs(pcstr logDir, pcstr baseFileName, size_t maxKeep = 5);

// Explicit log directory; overrides the `$logs$` VFS alias in CreateLog. `nullptr`/"" = reset.
void SetLogDirectory(pcstr dir);

// Builds the log name, rotates old logs and opens the writer. Without registered VFS hooks the
// path comes from SetLogDirectory() (or the CWD) and the log stays in memory only.
void CreateLog(bool no_log = false);
void InitLog();
void CloseLog();
void FlushLog();

extern xr_vector<xr_string> LogFile;
extern bool LogExecCB;

#endif
