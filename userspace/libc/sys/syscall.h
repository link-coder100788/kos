#ifndef C_SYS_SYSCALL_H
#define C_SYS_SYSCALL_H

// Linux's syscall() for software that calls the kernel by number (linux.c).
// KOS's kernel isn't Linux's: syscall() does what a few numbers mean
// (gettid, getpid, getppid, futex's wait and wake) and fails with ENOSYS
// for the rest. Numbers are AArch64 Linux's.

#include "../__kos_c.h"
__KOS_BEGIN_C

#define SYS_futex 98
#define SYS_sched_getaffinity 123
#define SYS_getcpu 168
#define SYS_getpid 172
#define SYS_getppid 173
#define SYS_gettid 178
#define SYS_membarrier 283
#define __NR_futex SYS_futex
#define __NR_gettid SYS_gettid
#define __NR_getpid SYS_getpid
#define __NR_membarrier SYS_membarrier

long syscall(long number, ...) __KOS_NOTHROW;

__KOS_END_C
#endif // C_SYS_SYSCALL_H
