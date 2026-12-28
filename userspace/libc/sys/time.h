#ifndef C_SYS_TIME_H
#define C_SYS_TIME_H

#include "../__kos_c.h"
__KOS_BEGIN_C

// The time, to the millisecond: the clock chip's time at the first call,
// moved on by the uptime counter since, so it never goes backwards.

__KOS_END_C
#include "../time.h"
__KOS_BEGIN_C

struct timeval {
    time_t tv_sec;
    long tv_usec;
};

// Fills *tv with the time since 1970-01-01 00:00 UTC (tv_usec in whole
// milliseconds). `tz` is ignored (pass NULL). Returns 0, or -1 if the
// clock can't be read.
int gettimeofday(struct timeval* tv, void* tz) __KOS_NOTHROW;
// KOS's files keep their own times, which programs can't set: utimes
// fails with ENOENT if path doesn't exist, and ENOTSUP if it does (file.c).
int utimes(const char* path, const struct timeval times[2]) __KOS_NOTHROW;

// Interval timers (posix.c). Only ITIMER_REAL is here: it sends SIGALRM
// when it_value has passed, then every it_interval (if not zero). It's
// the same timer alarm() sets. ITIMER_VIRTUAL and ITIMER_PROF fail with
// EINVAL (KOS doesn't keep CPU time per program).
#define ITIMER_REAL 0
#define ITIMER_VIRTUAL 1
#define ITIMER_PROF 2
struct itimerval {
    struct timeval it_interval;
    struct timeval it_value;
};
int setitimer(int which, const struct itimerval* value, struct itimerval* old) __KOS_NOTHROW;
int getitimer(int which, struct itimerval* value) __KOS_NOTHROW;

// As on most Unix systems, sys/time.h also gives select (sys/select.h).
__KOS_END_C
#include "select.h"
__KOS_BEGIN_C

__KOS_END_C
#endif //C_SYS_TIME_H
