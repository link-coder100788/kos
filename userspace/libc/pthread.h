#ifndef C_PTHREAD_H
#define C_PTHREAD_H

#include "__kos_c.h"
__KOS_BEGIN_C

// POSIX threads (pthread.c). Each thread is a kernel task in the program's
// address space, sharing its memory, files and signal handlers; the
// kernel spreads them over the cores that run programs (two under QEMU).
// Blocking (mutexes, condition variables, joins, semaphores) is done on
// the kernel's futex, so a waiting thread uses no CPU.
//
// Each thread has its own errno, signal mask and thread-local storage
// (`__thread` / `_Thread_local` variables, from clang; tcc has none). A
// thread's stack comes from mmap, with a guard page below it.
//
// Ending: returning from the start function is pthread_exit. exit() from
// any thread, a crash in any thread, or a signal that ends the program
// ends every thread. When the last thread exits, the program exits with
// status 0.
//
// Not supported: cancellation at points other than pthread_testcancel
// (pthread_cancel only sets a flag), process-shared and robust mutexes,
// priority scheduling, and fork.

__KOS_END_C
#include "sys/types.h"
__KOS_BEGIN_C
__KOS_END_C
#include "time.h"
__KOS_BEGIN_C
__KOS_END_C
#include "sched.h"
__KOS_BEGIN_C
__KOS_END_C
#include "signal.h"
__KOS_BEGIN_C

// ---- types --------------------------------------------------------------------------

typedef unsigned long pthread_t;  // the thread's control block
typedef unsigned int pthread_key_t;
typedef int pthread_once_t;
typedef volatile int pthread_spinlock_t;

typedef struct {
    size_t stacksize;
    size_t guardsize;
    void* stackaddr;   // NULL: the library maps one
    int detachstate;
    int policy;
    int priority;
} pthread_attr_t;

typedef struct {
    volatile int lock;   // 0 free, 1 taken, 2 taken and waited for
    int type;
    volatile int owner;  // the owner's thread id (recursive and errorcheck)
    int count;           // recursive depth
} pthread_mutex_t;

typedef struct {
    int type;
    int pshared;
} pthread_mutexattr_t;

typedef struct {
    volatile int seq;    // bumped by every signal and broadcast
    int clock;           // CLOCK_REALTIME (the default) or CLOCK_MONOTONIC
} pthread_cond_t;

typedef struct {
    int clock;
    int pshared;
} pthread_condattr_t;

typedef struct {
    pthread_mutex_t lock;
    pthread_cond_t readers_cv;
    pthread_cond_t writers_cv;
    int readers;         // holding it to read
    int writer;          // a writer holds it
    int writers_waiting;
} pthread_rwlock_t;

typedef struct {
    int pshared;
} pthread_rwlockattr_t;

typedef struct {
    pthread_mutex_t lock;
    pthread_cond_t cv;
    unsigned count;
    unsigned waiting;
    unsigned generation;
} pthread_barrier_t;

typedef struct {
    int pshared;
} pthread_barrierattr_t;

// ---- constants ----------------------------------------------------------------------

#define PTHREAD_CREATE_JOINABLE 0
#define PTHREAD_CREATE_DETACHED 1

#define PTHREAD_MUTEX_NORMAL 0
#define PTHREAD_MUTEX_RECURSIVE 1
#define PTHREAD_MUTEX_ERRORCHECK 2
#define PTHREAD_MUTEX_DEFAULT PTHREAD_MUTEX_NORMAL
#define PTHREAD_MUTEX_STALLED 0
#define PTHREAD_MUTEX_ROBUST 1

#define PTHREAD_PROCESS_PRIVATE 0
#define PTHREAD_PROCESS_SHARED 1

#define PTHREAD_PRIO_NONE 0
#define PTHREAD_PRIO_INHERIT 1
#define PTHREAD_PRIO_PROTECT 2

#define PTHREAD_INHERIT_SCHED 0
#define PTHREAD_EXPLICIT_SCHED 1
#define PTHREAD_SCOPE_SYSTEM 0
#define PTHREAD_SCOPE_PROCESS 1

#define PTHREAD_CANCEL_ENABLE 0
#define PTHREAD_CANCEL_DISABLE 1
#define PTHREAD_CANCEL_DEFERRED 0
#define PTHREAD_CANCEL_ASYNCHRONOUS 1
#define PTHREAD_CANCELED ((void*)-1)

#define PTHREAD_BARRIER_SERIAL_THREAD (-1)

#define PTHREAD_KEYS_MAX 128
#define PTHREAD_DESTRUCTOR_ITERATIONS 4
#define PTHREAD_STACK_MIN 16384
#define PTHREAD_THREADS_MAX 256

#define PTHREAD_MUTEX_INITIALIZER {0, PTHREAD_MUTEX_NORMAL, 0, 0}
#define PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP {0, PTHREAD_MUTEX_RECURSIVE, 0, 0}
#define PTHREAD_ERRORCHECK_MUTEX_INITIALIZER_NP {0, PTHREAD_MUTEX_ERRORCHECK, 0, 0}
#define PTHREAD_COND_INITIALIZER {0, CLOCK_REALTIME}
#define PTHREAD_RWLOCK_INITIALIZER {PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, PTHREAD_COND_INITIALIZER, 0, 0, 0}
#define PTHREAD_ONCE_INIT 0

// ---- threads ------------------------------------------------------------------------

// Starts start(arg) on a new thread, putting its id in *thread. attr may
// be NULL (a joinable thread with a 2 MiB stack). 0, or EAGAIN (too many
// threads), ENOMEM or EINVAL.
int pthread_create(pthread_t* thread, const pthread_attr_t* attr, void* (*start)(void*), void* arg);
// Waits for thread to end and puts what it returned in *result (if not
// NULL). 0, or ESRCH, EINVAL (detached) or EDEADLK (itself).
int pthread_join(pthread_t thread, void** result) __KOS_NOTHROW;
// Makes thread clean up after itself when it ends: it can't be joined.
int pthread_detach(pthread_t thread) __KOS_NOTHROW;
// Ends the calling thread with `result`, after its cleanup handlers and
// key destructors.
__attribute__((noreturn)) void pthread_exit(void* result) __KOS_NOTHROW;
pthread_t pthread_self(void) __KOS_NOTHROW;
int pthread_equal(pthread_t a, pthread_t b) __KOS_NOTHROW;
// Sends sig to one thread of this program.
int pthread_kill(pthread_t thread, int sig) __KOS_NOTHROW;
// Only sets a flag that pthread_testcancel acts on.
int pthread_cancel(pthread_t thread) __KOS_NOTHROW;
void pthread_testcancel(void) __KOS_NOTHROW;
int pthread_setcancelstate(int state, int* old) __KOS_NOTHROW;
int pthread_setcanceltype(int type, int* old) __KOS_NOTHROW;
// Names show in the log; at most 15 characters.
int pthread_setname_np(pthread_t thread, const char* name) __KOS_NOTHROW;
// The clock of a thread's CPU time, for clock_gettime: the calling
// thread's own (CLOCK_THREAD_CPUTIME_ID); ESRCH for any other (linux.c).
__KOS_END_C
#include "time.h"
__KOS_BEGIN_C
int pthread_getcpuclockid(pthread_t thread, clockid_t* clock) __KOS_NOTHROW;
int pthread_getname_np(pthread_t thread, char* name, size_t size) __KOS_NOTHROW;
// The kernel's id for the thread (what the log and ps show).
pid_t pthread_gettid_np(pthread_t thread) __KOS_NOTHROW;
pid_t gettid(void) __KOS_NOTHROW;
// No fork, so nothing to do: 0.
int pthread_atfork(void (*prepare)(void), void (*parent)(void), void (*child)(void)) __KOS_NOTHROW;
// The thread's attributes (its stack's place and size).
int pthread_getattr_np(pthread_t thread, pthread_attr_t* attr) __KOS_NOTHROW;
// Priorities don't exist on KOS: these keep and give back what they're told.
int pthread_setschedparam(pthread_t thread, int policy, const struct sched_param* param) __KOS_NOTHROW;
int pthread_getschedparam(pthread_t thread, int* policy, struct sched_param* param) __KOS_NOTHROW;
int pthread_getconcurrency(void) __KOS_NOTHROW;
int pthread_setconcurrency(int level) __KOS_NOTHROW;
int pthread_yield(void) __KOS_NOTHROW;

int pthread_attr_init(pthread_attr_t* attr) __KOS_NOTHROW;
int pthread_attr_destroy(pthread_attr_t* attr) __KOS_NOTHROW;
int pthread_attr_setdetachstate(pthread_attr_t* attr, int state) __KOS_NOTHROW;
int pthread_attr_getdetachstate(const pthread_attr_t* attr, int* state) __KOS_NOTHROW;
int pthread_attr_setstacksize(pthread_attr_t* attr, size_t size) __KOS_NOTHROW;
int pthread_attr_getstacksize(const pthread_attr_t* attr, size_t* size) __KOS_NOTHROW;
int pthread_attr_setguardsize(pthread_attr_t* attr, size_t size) __KOS_NOTHROW;
int pthread_attr_getguardsize(const pthread_attr_t* attr, size_t* size) __KOS_NOTHROW;
// A stack the caller made (at least PTHREAD_STACK_MIN, 16-byte aligned);
// it's the caller's to free after the thread ends.
int pthread_attr_setstack(pthread_attr_t* attr, void* addr, size_t size) __KOS_NOTHROW;
int pthread_attr_getstack(const pthread_attr_t* attr, void** addr, size_t* size) __KOS_NOTHROW;
int pthread_attr_setschedpolicy(pthread_attr_t* attr, int policy) __KOS_NOTHROW;
int pthread_attr_getschedpolicy(const pthread_attr_t* attr, int* policy) __KOS_NOTHROW;
int pthread_attr_setschedparam(pthread_attr_t* attr, const struct sched_param* param) __KOS_NOTHROW;
int pthread_attr_getschedparam(const pthread_attr_t* attr, struct sched_param* param) __KOS_NOTHROW;
int pthread_attr_setinheritsched(pthread_attr_t* attr, int inherit) __KOS_NOTHROW;
int pthread_attr_getinheritsched(const pthread_attr_t* attr, int* inherit) __KOS_NOTHROW;
int pthread_attr_setscope(pthread_attr_t* attr, int scope) __KOS_NOTHROW;
int pthread_attr_getscope(const pthread_attr_t* attr, int* scope) __KOS_NOTHROW;

// ---- cleanup handlers -----------------------------------------------------------------

struct kos_cleanup {
    void (*fn)(void*);
    void* arg;
    struct kos_cleanup* next;
};
void __kos_cleanup_push(struct kos_cleanup* c, void (*fn)(void*), void* arg) __KOS_NOTHROW;
void __kos_cleanup_pop(struct kos_cleanup* c, int run) __KOS_NOTHROW;
// Runs fn(arg) if the thread exits (pthread_exit) between these two, or at
// pthread_cleanup_pop(1). They must pair up in the same block.
#define pthread_cleanup_push(fn, arg) do { struct kos_cleanup __kos_c; __kos_cleanup_push(&__kos_c, (fn), (arg));
#define pthread_cleanup_pop(run) __kos_cleanup_pop(&__kos_c, (run)); } while (0)

// ---- once and keys -------------------------------------------------------------------

// Runs init once, whichever threads call this; the others wait for it.
int pthread_once(pthread_once_t* once, void (*init)(void));
// A key each thread can keep its own value under (NULL to start with). At
// thread exit, destructor(value) runs for each non-NULL value. EAGAIN once
// PTHREAD_KEYS_MAX are taken.
int pthread_key_create(pthread_key_t* key, void (*destructor)(void*)) __KOS_NOTHROW;
int pthread_key_delete(pthread_key_t key) __KOS_NOTHROW;
void* pthread_getspecific(pthread_key_t key) __KOS_NOTHROW;
int pthread_setspecific(pthread_key_t key, const void* value) __KOS_NOTHROW;

// ---- mutexes ------------------------------------------------------------------------

int pthread_mutex_init(pthread_mutex_t* m, const pthread_mutexattr_t* attr) __KOS_NOTHROW;
int pthread_mutex_destroy(pthread_mutex_t* m) __KOS_NOTHROW;
int pthread_mutex_lock(pthread_mutex_t* m) __KOS_NOTHROW;
// EBUSY if it's taken.
int pthread_mutex_trylock(pthread_mutex_t* m) __KOS_NOTHROW;
// Gives up at abstime (CLOCK_REALTIME): ETIMEDOUT.
int pthread_mutex_timedlock(pthread_mutex_t* m, const struct timespec* abstime) __KOS_NOTHROW;
// EPERM if an errorcheck or recursive mutex isn't the caller's.
int pthread_mutex_unlock(pthread_mutex_t* m) __KOS_NOTHROW;
int pthread_mutex_consistent(pthread_mutex_t* m) __KOS_NOTHROW;

int pthread_mutexattr_init(pthread_mutexattr_t* attr) __KOS_NOTHROW;
int pthread_mutexattr_destroy(pthread_mutexattr_t* attr) __KOS_NOTHROW;
int pthread_mutexattr_settype(pthread_mutexattr_t* attr, int type) __KOS_NOTHROW;
int pthread_mutexattr_gettype(const pthread_mutexattr_t* attr, int* type) __KOS_NOTHROW;
// Only PTHREAD_PROCESS_PRIVATE (EINVAL otherwise); protocol and robustness
// are accepted and ignored.
int pthread_mutexattr_setpshared(pthread_mutexattr_t* attr, int pshared) __KOS_NOTHROW;
int pthread_mutexattr_getpshared(const pthread_mutexattr_t* attr, int* pshared) __KOS_NOTHROW;
int pthread_mutexattr_setprotocol(pthread_mutexattr_t* attr, int protocol) __KOS_NOTHROW;
int pthread_mutexattr_setrobust(pthread_mutexattr_t* attr, int robust) __KOS_NOTHROW;

// ---- condition variables -------------------------------------------------------------

int pthread_cond_init(pthread_cond_t* c, const pthread_condattr_t* attr) __KOS_NOTHROW;
int pthread_cond_destroy(pthread_cond_t* c) __KOS_NOTHROW;
// Unlocks m, waits to be signalled, and locks m again. It can wake without
// a signal, as POSIX allows: check what you're waiting for in a loop.
int pthread_cond_wait(pthread_cond_t* c, pthread_mutex_t* m) __KOS_NOTHROW;
// Gives up at abstime (on the cond's clock): ETIMEDOUT, with m locked.
int pthread_cond_timedwait(pthread_cond_t* c, pthread_mutex_t* m, const struct timespec* abstime) __KOS_NOTHROW;
int pthread_cond_signal(pthread_cond_t* c) __KOS_NOTHROW;
int pthread_cond_broadcast(pthread_cond_t* c) __KOS_NOTHROW;

int pthread_condattr_init(pthread_condattr_t* attr) __KOS_NOTHROW;
int pthread_condattr_destroy(pthread_condattr_t* attr) __KOS_NOTHROW;
int pthread_condattr_setclock(pthread_condattr_t* attr, clockid_t clock) __KOS_NOTHROW;
int pthread_condattr_getclock(const pthread_condattr_t* attr, clockid_t* clock) __KOS_NOTHROW;
int pthread_condattr_setpshared(pthread_condattr_t* attr, int pshared) __KOS_NOTHROW;
int pthread_condattr_getpshared(const pthread_condattr_t* attr, int* pshared) __KOS_NOTHROW;

// ---- read-write locks, spinlocks, barriers ---------------------------------------

// Many readers or one writer; a waiting writer goes before new readers.
int pthread_rwlock_init(pthread_rwlock_t* l, const pthread_rwlockattr_t* attr) __KOS_NOTHROW;
int pthread_rwlock_destroy(pthread_rwlock_t* l) __KOS_NOTHROW;
int pthread_rwlock_rdlock(pthread_rwlock_t* l) __KOS_NOTHROW;
int pthread_rwlock_tryrdlock(pthread_rwlock_t* l) __KOS_NOTHROW;
int pthread_rwlock_timedrdlock(pthread_rwlock_t* l, const struct timespec* abstime) __KOS_NOTHROW;
int pthread_rwlock_wrlock(pthread_rwlock_t* l) __KOS_NOTHROW;
int pthread_rwlock_trywrlock(pthread_rwlock_t* l) __KOS_NOTHROW;
int pthread_rwlock_timedwrlock(pthread_rwlock_t* l, const struct timespec* abstime) __KOS_NOTHROW;
int pthread_rwlock_unlock(pthread_rwlock_t* l) __KOS_NOTHROW;
int pthread_rwlockattr_init(pthread_rwlockattr_t* attr) __KOS_NOTHROW;
int pthread_rwlockattr_destroy(pthread_rwlockattr_t* attr) __KOS_NOTHROW;
int pthread_rwlockattr_setpshared(pthread_rwlockattr_t* attr, int pshared) __KOS_NOTHROW;

int pthread_spin_init(pthread_spinlock_t* s, int pshared) __KOS_NOTHROW;
int pthread_spin_destroy(pthread_spinlock_t* s) __KOS_NOTHROW;
int pthread_spin_lock(pthread_spinlock_t* s) __KOS_NOTHROW;
int pthread_spin_trylock(pthread_spinlock_t* s) __KOS_NOTHROW;
int pthread_spin_unlock(pthread_spinlock_t* s) __KOS_NOTHROW;

// count threads wait at pthread_barrier_wait until all have come; one of
// them gets PTHREAD_BARRIER_SERIAL_THREAD, the rest 0.
int pthread_barrier_init(pthread_barrier_t* b, const pthread_barrierattr_t* attr, unsigned count) __KOS_NOTHROW;
int pthread_barrier_destroy(pthread_barrier_t* b) __KOS_NOTHROW;
int pthread_barrier_wait(pthread_barrier_t* b) __KOS_NOTHROW;
int pthread_barrierattr_init(pthread_barrierattr_t* attr) __KOS_NOTHROW;
int pthread_barrierattr_destroy(pthread_barrierattr_t* attr) __KOS_NOTHROW;

__KOS_END_C
#endif //C_PTHREAD_H
