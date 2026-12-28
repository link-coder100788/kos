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
int sched_yield(void) __KOS_NOTHROW;
// Which core this is running on: always 0 (KOS doesn't say).
int sched_getcpu(void) __KOS_NOTHROW;

// CPU sets, for affinity (linux.c). A program may run on any of the cores
// that run programs: sched_getaffinity gives those, and sched_setaffinity
// accepts any set (KOS doesn't pin programs to cores).
#define CPU_SETSIZE 1024
typedef struct {
    unsigned long __bits[CPU_SETSIZE / (8 * sizeof(unsigned long))];
} cpu_set_t;
#define __CPU_WORD(cpu) ((cpu) / (8 * sizeof(unsigned long)))
#define __CPU_BIT(cpu) (1UL << ((cpu) % (8 * sizeof(unsigned long))))
#define CPU_ZERO(set) __builtin_memset((set), 0, sizeof(cpu_set_t))
#define CPU_SET(cpu, set) ((set)->__bits[__CPU_WORD(cpu)] |= __CPU_BIT(cpu))
#define CPU_CLR(cpu, set) ((set)->__bits[__CPU_WORD(cpu)] &= ~__CPU_BIT(cpu))
#define CPU_ISSET(cpu, set) (((set)->__bits[__CPU_WORD(cpu)] & __CPU_BIT(cpu)) != 0)
#define CPU_COUNT(set) __kos_cpu_count(sizeof(cpu_set_t), (set))
#define CPU_ALLOC_SIZE(n) ((((n) + 63) / 64) * 8)
#define CPU_ALLOC(n) ((cpu_set_t*)__builtin_calloc(1, CPU_ALLOC_SIZE(n)))
#define CPU_FREE(set) __builtin_free(set)
#define CPU_ZERO_S(size, set) __builtin_memset((set), 0, (size))
#define CPU_SET_S(cpu, size, set) CPU_SET(cpu, set)
#define CPU_ISSET_S(cpu, size, set) ((size_t)__CPU_WORD(cpu) < (size) / sizeof(unsigned long) && CPU_ISSET(cpu, set))
#define CPU_COUNT_S(size, set) __kos_cpu_count((size), (set))
int __kos_cpu_count(size_t size, const cpu_set_t* set) __KOS_NOTHROW;
int sched_getaffinity(pid_t pid, size_t size, cpu_set_t* set) __KOS_NOTHROW;
int sched_setaffinity(pid_t pid, size_t size, const cpu_set_t* set) __KOS_NOTHROW;

__KOS_END_C
#endif //C_SCHED_H
