#ifndef C_LINUX_FUTEX_H
#define C_LINUX_FUTEX_H

// Linux's futex operations, for syscall(SYS_futex, ...) (linux.c): KOS's
// futexes do FUTEX_WAIT and FUTEX_WAKE (private or not: KOS's are all
// private to a program). The rest fail with ENOSYS.

#define FUTEX_WAIT 0
#define FUTEX_WAKE 1
#define FUTEX_PRIVATE_FLAG 128
#define FUTEX_CLOCK_REALTIME 256
#define FUTEX_WAIT_PRIVATE (FUTEX_WAIT | FUTEX_PRIVATE_FLAG)
#define FUTEX_WAKE_PRIVATE (FUTEX_WAKE | FUTEX_PRIVATE_FLAG)

#endif // C_LINUX_FUTEX_H
