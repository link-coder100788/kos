#ifndef C_SYS_TIMES_H
#define C_SYS_TIMES_H

// times (posix.c): KOS keeps no CPU time per program, so every field is
// the time since the program started, in sysconf(_SC_CLK_TCK) ticks.

#include "sys/types.h"
#include "time.h"

struct tms {
    clock_t tms_utime;
    clock_t tms_stime;
    clock_t tms_cutime;
    clock_t tms_cstime;
};

// Fills *buf and returns the ticks since KOS started.
clock_t times(struct tms* buf);

#endif //C_SYS_TIMES_H
