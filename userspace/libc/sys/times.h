#ifndef C_SYS_TIMES_H
#define C_SYS_TIMES_H

#include "../__kos_c.h"
__KOS_BEGIN_C

// times (posix.c): KOS keeps no CPU time per program, so every field is
// the time since the program started, in sysconf(_SC_CLK_TCK) ticks.

__KOS_END_C
#include "sys/types.h"
__KOS_BEGIN_C
__KOS_END_C
#include "time.h"
__KOS_BEGIN_C

struct tms {
    clock_t tms_utime;
    clock_t tms_stime;
    clock_t tms_cutime;
    clock_t tms_cstime;
};

// Fills *buf and returns the ticks since KOS started.
clock_t times(struct tms* buf) __KOS_NOTHROW;

__KOS_END_C
#endif //C_SYS_TIMES_H
