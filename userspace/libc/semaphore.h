#ifndef C_SEMAPHORE_H
#define C_SEMAPHORE_H

#include "__kos_c.h"
__KOS_BEGIN_C

// Counting semaphores between the threads of a program (pthread.c), on
// the kernel's futex. Named semaphores (sem_open) and ones shared between
// programs aren't supported.

__KOS_END_C
#include "time.h"
__KOS_BEGIN_C

typedef struct {
    volatile int value;
    volatile int waiters;
} sem_t;

#define SEM_FAILED ((sem_t*)0)
#define SEM_VALUE_MAX 0x7fffffff

// value to start with; pshared must be 0 (EINVAL... ENOSYS otherwise).
int sem_init(sem_t* s, int pshared, unsigned value) __KOS_NOTHROW;
int sem_destroy(sem_t* s) __KOS_NOTHROW;
// Takes one, waiting while there are none: -1 with EINTR if a handled
// signal came first.
int sem_wait(sem_t* s) __KOS_NOTHROW;
// -1 with EAGAIN if there are none.
int sem_trywait(sem_t* s) __KOS_NOTHROW;
// sem_wait that gives up at abstime (CLOCK_REALTIME): ETIMEDOUT.
int sem_timedwait(sem_t* s, const struct timespec* abstime) __KOS_NOTHROW;
// Gives one back, waking a waiter.
int sem_post(sem_t* s) __KOS_NOTHROW;
int sem_getvalue(sem_t* s, int* value) __KOS_NOTHROW;
// Not on KOS: SEM_FAILED with ENOSYS.
sem_t* sem_open(const char* name, int flags, ...) __KOS_NOTHROW;
int sem_close(sem_t* s) __KOS_NOTHROW;
int sem_unlink(const char* name) __KOS_NOTHROW;

__KOS_END_C
#endif //C_SEMAPHORE_H
