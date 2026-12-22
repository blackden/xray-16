#include "stdafx.h"
#include "core/Threading/ScopeLock.hpp"
#include "core/Threading/Lock.hpp"
#include "core/xrDebug.h"

ScopeLock::ScopeLock(Lock* SyncObject) : syncObject(SyncObject)
{
    R_ASSERT(syncObject);
    syncObject->Enter();
}

ScopeLock::~ScopeLock()
{
    syncObject->Leave();
}
