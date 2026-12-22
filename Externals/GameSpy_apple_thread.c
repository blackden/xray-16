// macOS replacement for GameSpy's common/gsPlatformThread.c.
//
// Upstream macosx/gsThreadMacOSX.c ships gsiInterlockedIncrement/Decrement as
// "unsupported" stubs that always return 1 and never touch *value. gsCore
// relies on them for its reference count (gsCore.c: `== 1` on init, `> 0` on
// shutdown), so with the stubs mRefCount stays 0, gsCoreIsShutdown() reports
// GSCore_SHUTDOWN_COMPLETE and scInitialize() fails with
// SCResult_CORE_NOT_INITIALIZED.
//
// This file compiles the upstream pthread/critical-section/semaphore code
// unchanged, renames the two stubs out of the way and provides real atomic
// implementations. The GameSpy submodule itself stays untouched; CMake marks
// gsPlatformThread.c HEADER_FILE_ONLY on Apple and builds this file instead.
#if !defined(GSI_NO_THREADS)

// Pull in the public declarations first, under their real names.
#include "gsCommon.h"

#define gsiInterlockedIncrement oxr_gsiInterlockedIncrement_unsupported_stub
#define gsiInterlockedDecrement oxr_gsiInterlockedDecrement_unsupported_stub
#include "macosx/gsThreadMacOSX.c"
#undef gsiInterlockedIncrement
#undef gsiInterlockedDecrement

// Returns the incremented value, like InterlockedIncrement on Win32.
gsi_u32 gsiInterlockedIncrement(gsi_u32* value)
{
    return __atomic_add_fetch(value, 1, __ATOMIC_SEQ_CST);
}

// Returns the decremented value (1 -> 0 returns 0), like InterlockedDecrement.
gsi_u32 gsiInterlockedDecrement(gsi_u32* value)
{
    return __atomic_sub_fetch(value, 1, __ATOMIC_SEQ_CST);
}

#endif // GSI_NO_THREADS
