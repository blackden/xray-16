#include "stdafx.h"
#pragma hdrstop

#include <time.h>

char* timestamp(string64& dest)
{
    time_t now = time(nullptr);
    struct tm tstruct;

    localtime_r(&now, &tstruct); // thread-safe for posix systems

    strftime(dest, sizeof(dest), "%m-%d-%y_%H-%M-%S", &tstruct);

    return dest;
}
