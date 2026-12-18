#ifndef C_SYS_TIME_H
#define C_SYS_TIME_H

// The time, to the millisecond: the clock chip's time at the first call,
// moved on by the uptime counter since, so it never goes backwards.

#include "../time.h"

struct timeval {
    time_t tv_sec;
    long tv_usec;
};

// Fills *tv with the time since 1970-01-01 00:00 UTC (tv_usec in whole
// milliseconds). `tz` is ignored (pass NULL). Returns 0, or -1 if the
// clock can't be read.
int gettimeofday(struct timeval* tv, void* tz);

// As on most Unix systems, sys/time.h also gives select (sys/select.h).
#include "select.h"

#endif //C_SYS_TIME_H
