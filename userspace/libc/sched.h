#ifndef C_SCHED_H
#define C_SCHED_H

#include "__kos_c.h"
__KOS_BEGIN_C

// Scheduling (posix.c).

__KOS_END_C
#include "sys/types.h"
__KOS_BEGIN_C

struct sched_param {
    int sched_priority;
};

#define SCHED_OTHER 0
#define SCHED_FIFO 1
#define SCHED_RR 2

// Gives the rest of this time slice to another task. 0.
int sched_yield(void);
// Which core this is running on: always 0 (KOS doesn't say).
int sched_getcpu(void);

__KOS_END_C
#endif //C_SCHED_H
