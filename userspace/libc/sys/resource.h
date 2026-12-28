#ifndef C_SYS_RESOURCE_H
#define C_SYS_RESOURCE_H

#include "../__kos_c.h"
__KOS_BEGIN_C

// Limits and usage (posix.c). The limits are what KOS has fixed: 64 open
// files, an 8 MiB stack; everything else is unlimited. setrlimit accepts
// lower limits and remembers them, but KOS doesn't enforce them.

__KOS_END_C
#include "sys/types.h"
__KOS_BEGIN_C
__KOS_END_C
#include "sys/time.h"
__KOS_BEGIN_C

typedef unsigned long rlim_t;

#define RLIM_INFINITY (~0UL)
#define RLIM_SAVED_MAX RLIM_INFINITY
#define RLIM_SAVED_CUR RLIM_INFINITY

#define RLIMIT_CPU 0
#define RLIMIT_FSIZE 1
#define RLIMIT_DATA 2
#define RLIMIT_STACK 3
#define RLIMIT_CORE 4
#define RLIMIT_RSS 5
#define RLIMIT_NPROC 6
#define RLIMIT_NOFILE 7
#define RLIMIT_MEMLOCK 8
#define RLIMIT_AS 9
#define RLIM_NLIMITS 16

#define RUSAGE_SELF 0
#define RUSAGE_CHILDREN (-1)
#define RUSAGE_THREAD 1

#define PRIO_PROCESS 0
#define PRIO_PGRP 1
#define PRIO_USER 2

struct rlimit {
    rlim_t rlim_cur;
    rlim_t rlim_max;
};

struct rusage {
    struct timeval ru_utime;   // how long the program has run (KOS doesn't split user and system time)
    struct timeval ru_stime;
    long ru_maxrss;            // its heap's size, in KiB
    long ru_ixrss, ru_idrss, ru_isrss, ru_minflt, ru_majflt, ru_nswap;
    long ru_inblock, ru_oublock, ru_msgsnd, ru_msgrcv, ru_nsignals, ru_nvcsw, ru_nivcsw;
};

int getrlimit(int resource, struct rlimit* limit) __KOS_NOTHROW;
int setrlimit(int resource, const struct rlimit* limit) __KOS_NOTHROW;
int getrusage(int who, struct rusage* usage) __KOS_NOTHROW;
// Priorities don't exist on KOS: 0, and setpriority does nothing.
int getpriority(int which, id_t who) __KOS_NOTHROW;
int setpriority(int which, id_t who, int prio) __KOS_NOTHROW;

__KOS_END_C
#endif //C_SYS_RESOURCE_H
