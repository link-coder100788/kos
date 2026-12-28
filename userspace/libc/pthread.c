// POSIX threads (pthread.h) and semaphores (semaphore.h), on the kernel's
// threads and futex (process syscall 13: THREAD_CREATE 21, THREAD_EXIT 22,
// FUTEX_WAIT 23, FUTEX_WAKE 24, THREAD_SELF 25, TLS_INFO 26,
// THREAD_SIGNAL 27) and the atomics in atomic.s.
//
// A thread's memory is one mmap: a guard page, its stack, then its TLS
// block (AArch64's variant 1: the thread pointer, TPIDR_EL0, points at a
// 16-byte control block, and the program's TLS image follows at its
// alignment), then its struct kos_thread. The control block's second word
// points at that struct, which is how pthread_self and errno find it. The
// kernel lays out the first thread's TLS block itself; its struct is made
// the first time it's needed.

#include "pthread.h"
#include "semaphore.h"
#include "sys/mman.h"
#include "stdlib.h"
#include "string.h"
#include "errno.h"
#include "limits.h"
#include "unistd.h"
#include "sys.h"
#include "syscall.h"

// atomic.s
int __kos_cas32(volatile int* p, int expected, int desired);
int __kos_swap32(volatile int* p, int v);
int __kos_add32(volatile int* p, int v);
int __kos_load32(volatile int* p);
void __kos_store32(volatile int* p, int v);
void* __kos_get_tp(void);
__attribute__((noreturn)) void __kos_unmap_and_exit(void* addr, size_t len);

#define KFAIL ((uint64_t)-1)
#define DEFAULT_STACK (2UL << 20)
#define PAGE 4096UL

// A thread's state, for join and detach.
enum { JOINABLE, DETACHED, EXITED };

struct kos_thread {
    int err;                 // errno, for threads other than the first
    int is_main;             // the program's first thread
    volatile int tid;        // the kernel's id for it
    volatile int exit_word;  // 1 while it runs; the kernel makes it 0 (and wakes joiners) as it ends
    volatile int state;      // JOINABLE, DETACHED or EXITED
    void* (*start)(void*);
    void* arg;
    void* result;
    void* map;               // its mmap, to unmap when it's done with (NULL: none)
    size_t map_size;
    void* stack;             // its stack's lowest address, and size
    size_t stack_size;
    size_t guard_size;
    void* keys[PTHREAD_KEYS_MAX];
    struct kos_cleanup* cleanup;
    int cancel_requested;
    int cancel_state;
    char name[16];
};

// ---- the calling thread, and errno -----------------------------------------------

static int main_errno;
static struct kos_thread main_fallback;

int* __errno_location(void) {
    void** tp = __kos_get_tp();
    struct kos_thread* t = tp ? tp[1] : NULL;
    return t && !t->is_main ? &t->err : &main_errno;
}

pid_t gettid(void) {
    return (pid_t)KOS_SVC(0xd, 25, 0, 0, 0, 0, 0);
}

static struct kos_thread* self(void) {
    void** tp = __kos_get_tp();
    if (!tp) return &main_fallback;
    struct kos_thread* t = tp[1];
    if (t) return t;
    // The first thread, the first time: only it can get here, as every
    // other thread's struct is made before it starts.
    t = calloc(1, sizeof *t);
    if (!t) t = &main_fallback;
    t->is_main = 1;
    t->tid = gettid();
    t->exit_word = 1;
    t->state = JOINABLE;
    t->stack_size = 8UL << 20;
    t->stack = (void*)(0x4000000000UL - t->stack_size);
    tp[1] = t;
    return t;
}

pthread_t pthread_self(void) {
    return (pthread_t)self();
}

int pthread_equal(pthread_t a, pthread_t b) {
    return a == b;
}

pid_t pthread_gettid_np(pthread_t thread) {
    return ((struct kos_thread*)thread)->tid;
}

// ---- futex --------------------------------------------------------------------------

// Waits while *addr is expected, for at most timeout_ns (-1: for ever). 0
// when woken (or it wasn't expected), ETIMEDOUT, or EINTR for a signal.
int __kos_futex_wait(volatile int* addr, int expected, long long timeout_ns) {
    uint64_t r = KOS_SVC(0xd, 23, addr, (unsigned)expected, timeout_ns < 0 ? (uint64_t)-1 : (uint64_t)timeout_ns, 0, 0);
    if (r == (uint64_t)-2) return ETIMEDOUT;
    if (r == (uint64_t)-3) return EINTR;
    return 0;
}

int __kos_futex_wake(volatile int* addr, int n) {
    return (int)KOS_SVC(0xd, 24, addr, n, 0, 0, 0);
}

// Nanoseconds from now until abstime on clock: -1 for no abstime (wait
// for ever), 0 if it has passed.
static long long until(const struct timespec* abstime, clockid_t clock) {
    if (!abstime) return -1;
    struct timespec now;
    clock_gettime(clock, &now);
    long long ns = (long long)(abstime->tv_sec - now.tv_sec) * 1000000000LL + (abstime->tv_nsec - now.tv_nsec);
    return ns > 0 ? ns : 0;
}

static int bad_time(const struct timespec* t) {
    return t && (t->tv_nsec < 0 || t->tv_nsec >= 1000000000);
}

// ---- starting and ending threads -------------------------------------------------

// The TLS image (TLS_LAYOUT): where it is, .tdata's size, the whole
// size, its alignment, and where it goes from the thread pointer (the
// dynamic linker may have put libraries' TLS after the program's, which
// moves that). Asked each time: a kernel too old for TLS_LAYOUT gets
// TLS_INFO, without the offset.
static size_t round_up(size_t n, size_t to) {
    return (n + to - 1) / to * to;
}

static void tls_info(uint64_t tls[5]) {
    if (KOS_SVC(0xd, 41, tls, 0, 0, 0, 0) == (uint64_t)-1) {
        KOS_SVC(0xd, 26, tls, 0, 0, 0, 0);
        tls[4] = 0;
    }
    if (tls[3] < 16) tls[3] = 16;
    if (!tls[4]) tls[4] = round_up(16, tls[3]);
}

// Where every new thread starts: x0 is its struct, sp its stack's top.
static void thread_start(struct kos_thread* t) {
    t->tid = gettid();
    pthread_exit(t->start(t->arg));
}

int pthread_create(pthread_t* thread, const pthread_attr_t* attr, void* (*start)(void*), void* arg) {
    pthread_attr_t a;
    if (attr) a = *attr;
    else pthread_attr_init(&a);
    uint64_t tls[5];
    tls_info(tls);
    size_t align = tls[3];
    size_t tls_offset = tls[4];                        // the image, from the thread pointer
    size_t self_offset = round_up(tls_offset + tls[2], 16);
    size_t block = self_offset + sizeof(struct kos_thread) + align;  // room to align the pointer
    size_t guard = a.stackaddr ? 0 : round_up(a.guardsize, PAGE);
    size_t stack = a.stackaddr ? 0 : round_up(a.stacksize, PAGE);
    size_t size = guard + stack + round_up(block, PAGE);
    char* map = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (map == MAP_FAILED) return EAGAIN;
    if (guard) mprotect(map, guard, PROT_NONE);
    char* stack_top = a.stackaddr ? (char*)a.stackaddr + a.stacksize : map + guard + stack;
    stack_top = (char*)((unsigned long)stack_top & ~15UL);
    char* area = map + guard + stack;
    char* tp = (char*)round_up((size_t)area, align);
    if (tls[1]) memcpy(tp + tls_offset, (void*)tls[0], tls[1]);
    struct kos_thread* t = (struct kos_thread*)(tp + self_offset);
    ((void**)tp)[1] = t;
    t->start = start;
    t->arg = arg;
    t->exit_word = 1;
    t->state = a.detachstate == PTHREAD_CREATE_DETACHED ? DETACHED : JOINABLE;
    t->map = map;
    t->map_size = size;
    t->stack = a.stackaddr ? a.stackaddr : map + guard;
    t->stack_size = a.stackaddr ? a.stacksize : stack;
    t->guard_size = guard;
    // It starts with the creator's name, as the kernel does.
    memcpy(t->name, self()->name, sizeof t->name);
    uint64_t tid = KOS_SVC(0xd, 21, thread_start, stack_top, t, tp, &t->exit_word);
    if (tid == KFAIL) {
        munmap(map, size);
        return EAGAIN;
    }
    t->tid = (int)tid;
    if (thread) *thread = (pthread_t)t;
    return 0;
}

// Runs the calling thread's cleanup handlers and key destructors.
static void run_exit_handlers(struct kos_thread* t);

void pthread_exit(void* result) {
    struct kos_thread* t = self();
    run_exit_handlers(t);
    t->result = result;
    if (t->is_main) {
        // Its struct isn't in a mapping; joiners only need the word.
        __kos_store32(&t->exit_word, 0);
        __kos_futex_wake(&t->exit_word, INT_MAX);
        KOS_SVC(0xd, 22, 0, 0, 0, 0, 0);
    }
    if (__kos_cas32(&t->state, JOINABLE, EXITED) == DETACHED) {
        // No one will join it: it frees its own memory, stack and all.
        __kos_unmap_and_exit(t->map, t->map_size);
    }
    // The kernel clears exit_word and wakes the joiner.
    KOS_SVC(0xd, 22, 0, 0, 0, 0, 0);
    for (;;) {}
}

// Waits until thread t has really gone.
static void wait_gone(struct kos_thread* t) {
    int w;
    while ((w = __kos_load32(&t->exit_word)) != 0) __kos_futex_wait(&t->exit_word, w, -1);
}

int pthread_join(pthread_t thread, void** result) {
    struct kos_thread* t = (struct kos_thread*)thread;
    if (!t) return ESRCH;
    if (t == self()) return EDEADLK;
    if (__kos_load32(&t->state) == DETACHED) return EINVAL;
    wait_gone(t);
    if (result) *result = t->result;
    if (t->map) munmap(t->map, t->map_size);
    return 0;
}

int pthread_detach(pthread_t thread) {
    struct kos_thread* t = (struct kos_thread*)thread;
    if (!t) return ESRCH;
    int was = __kos_cas32(&t->state, JOINABLE, DETACHED);
    if (was == DETACHED) return EINVAL;
    if (was == EXITED) {
        // It ended already: clean up after it now.
        wait_gone(t);
        if (t->map) munmap(t->map, t->map_size);
    }
    return 0;
}

int pthread_kill(pthread_t thread, int sig) {
    struct kos_thread* t = (struct kos_thread*)thread;
    if (sig < 0 || sig >= NSIG) return EINVAL;
    if (!t || __kos_load32(&t->exit_word) == 0) return ESRCH;
    return KOS_SVC(0xd, 27, t->tid, sig, 0, 0, 0) == KFAIL ? ESRCH : 0;
}

int pthread_cancel(pthread_t thread) {
    struct kos_thread* t = (struct kos_thread*)thread;
    if (!t) return ESRCH;
    __kos_store32(&t->cancel_requested, 1);
    return 0;
}

void pthread_testcancel(void) {
    struct kos_thread* t = self();
    if (t->cancel_state == PTHREAD_CANCEL_ENABLE && __kos_load32(&t->cancel_requested)) pthread_exit(PTHREAD_CANCELED);
}

int pthread_setcancelstate(int state, int* old) {
    if (state != PTHREAD_CANCEL_ENABLE && state != PTHREAD_CANCEL_DISABLE) return EINVAL;
    struct kos_thread* t = self();
    if (old) *old = t->cancel_state;
    t->cancel_state = state;
    return 0;
}

int pthread_setcanceltype(int type, int* old) {
    if (old) *old = PTHREAD_CANCEL_DEFERRED;
    return type == PTHREAD_CANCEL_DEFERRED || type == PTHREAD_CANCEL_ASYNCHRONOUS ? 0 : EINVAL;
}

int pthread_setname_np(pthread_t thread, const char* name) {
    struct kos_thread* t = (struct kos_thread*)thread;
    if (strlen(name) >= sizeof t->name) return ERANGE;
    strcpy(t->name, name);
    return 0;
}

int pthread_getname_np(pthread_t thread, char* name, size_t size) {
    struct kos_thread* t = (struct kos_thread*)thread;
    if (strlen(t->name) >= size) return ERANGE;
    strcpy(name, t->name);
    return 0;
}

int pthread_atfork(void (*prepare)(void), void (*parent)(void), void (*child)(void)) {
    (void)prepare, (void)parent, (void)child;
    return 0;
}

int pthread_getattr_np(pthread_t thread, pthread_attr_t* attr) {
    struct kos_thread* t = (struct kos_thread*)thread;
    pthread_attr_init(attr);
    attr->stackaddr = t->stack;
    attr->stacksize = t->stack_size;
    attr->guardsize = t->guard_size;
    attr->detachstate = __kos_load32(&t->state) == DETACHED ? PTHREAD_CREATE_DETACHED : PTHREAD_CREATE_JOINABLE;
    return 0;
}

int pthread_setschedparam(pthread_t thread, int policy, const struct sched_param* param) {
    (void)thread, (void)policy, (void)param;
    return 0;
}

int pthread_getschedparam(pthread_t thread, int* policy, struct sched_param* param) {
    (void)thread;
    *policy = SCHED_OTHER;
    param->sched_priority = 0;
    return 0;
}

static int concurrency;

int pthread_getconcurrency(void) {
    return concurrency;
}

int pthread_setconcurrency(int level) {
    if (level < 0) return EINVAL;
    concurrency = level;
    return 0;
}

int pthread_yield(void) {
    return sched_yield();
}

// ---- attributes ---------------------------------------------------------------------

int pthread_attr_init(pthread_attr_t* attr) {
    memset(attr, 0, sizeof *attr);
    attr->stacksize = DEFAULT_STACK;
    attr->guardsize = PAGE;
    return 0;
}

int pthread_attr_destroy(pthread_attr_t* attr) {
    (void)attr;
    return 0;
}

int pthread_attr_setdetachstate(pthread_attr_t* attr, int state) {
    if (state != PTHREAD_CREATE_JOINABLE && state != PTHREAD_CREATE_DETACHED) return EINVAL;
    attr->detachstate = state;
    return 0;
}

int pthread_attr_getdetachstate(const pthread_attr_t* attr, int* state) {
    *state = attr->detachstate;
    return 0;
}

int pthread_attr_setstacksize(pthread_attr_t* attr, size_t size) {
    if (size < PTHREAD_STACK_MIN) return EINVAL;
    attr->stacksize = size;
    return 0;
}

int pthread_attr_getstacksize(const pthread_attr_t* attr, size_t* size) {
    *size = attr->stacksize;
    return 0;
}

int pthread_attr_setguardsize(pthread_attr_t* attr, size_t size) {
    attr->guardsize = size;
    return 0;
}

int pthread_attr_getguardsize(const pthread_attr_t* attr, size_t* size) {
    *size = attr->guardsize;
    return 0;
}

int pthread_attr_setstack(pthread_attr_t* attr, void* addr, size_t size) {
    if (size < PTHREAD_STACK_MIN || (unsigned long)addr % 16) return EINVAL;
    attr->stackaddr = addr;
    attr->stacksize = size;
    return 0;
}

int pthread_attr_getstack(const pthread_attr_t* attr, void** addr, size_t* size) {
    *addr = attr->stackaddr;
    *size = attr->stacksize;
    return 0;
}

int pthread_attr_setschedpolicy(pthread_attr_t* attr, int policy) {
    attr->policy = policy;
    return 0;
}

int pthread_attr_getschedpolicy(const pthread_attr_t* attr, int* policy) {
    *policy = attr->policy;
    return 0;
}

int pthread_attr_setschedparam(pthread_attr_t* attr, const struct sched_param* param) {
    attr->priority = param->sched_priority;
    return 0;
}

int pthread_attr_getschedparam(const pthread_attr_t* attr, struct sched_param* param) {
    param->sched_priority = attr->priority;
    return 0;
}

int pthread_attr_setinheritsched(pthread_attr_t* attr, int inherit) {
    (void)attr;
    return inherit == PTHREAD_INHERIT_SCHED || inherit == PTHREAD_EXPLICIT_SCHED ? 0 : EINVAL;
}

int pthread_attr_getinheritsched(const pthread_attr_t* attr, int* inherit) {
    (void)attr;
    *inherit = PTHREAD_INHERIT_SCHED;
    return 0;
}

int pthread_attr_setscope(pthread_attr_t* attr, int scope) {
    (void)attr;
    return scope == PTHREAD_SCOPE_SYSTEM ? 0 : ENOTSUP;
}

int pthread_attr_getscope(const pthread_attr_t* attr, int* scope) {
    (void)attr;
    *scope = PTHREAD_SCOPE_SYSTEM;
    return 0;
}

// ---- cleanup handlers, once and keys ---------------------------------------------

void __kos_cleanup_push(struct kos_cleanup* c, void (*fn)(void*), void* arg) {
    struct kos_thread* t = self();
    c->fn = fn;
    c->arg = arg;
    c->next = t->cleanup;
    t->cleanup = c;
}

void __kos_cleanup_pop(struct kos_cleanup* c, int run) {
    self()->cleanup = c->next;
    if (run) c->fn(c->arg);
}

static volatile int key_used[PTHREAD_KEYS_MAX];
static void (*key_destructors[PTHREAD_KEYS_MAX])(void*);

static void run_exit_handlers(struct kos_thread* t) {
    while (t->cleanup) {
        struct kos_cleanup* c = t->cleanup;
        t->cleanup = c->next;
        c->fn(c->arg);
    }
    for (int round = 0; round < PTHREAD_DESTRUCTOR_ITERATIONS; round++) {
        int ran = 0;
        for (int k = 0; k < PTHREAD_KEYS_MAX; k++) {
            void* v = t->keys[k];
            if (!v || !__kos_load32(&key_used[k])) continue;
            t->keys[k] = NULL;
            if (key_destructors[k]) {
                key_destructors[k](v);
                ran = 1;
            }
        }
        if (!ran) break;
    }
}

int pthread_once(pthread_once_t* once, void (*init)(void)) {
    volatile int* o = (volatile int*)once;
    if (__kos_load32(o) == 2) return 0;
    if (__kos_cas32(o, 0, 1) == 0) {
        init();
        __kos_store32(o, 2);
        __kos_futex_wake(o, INT_MAX);
        return 0;
    }
    int v;
    while ((v = __kos_load32(o)) != 2) __kos_futex_wait(o, v, -1);
    return 0;
}

int pthread_key_create(pthread_key_t* key, void (*destructor)(void*)) {
    for (int k = 0; k < PTHREAD_KEYS_MAX; k++) {
        if (__kos_cas32(&key_used[k], 0, 1) == 0) {
            key_destructors[k] = destructor;
            *key = (pthread_key_t)k;
            return 0;
        }
    }
    return EAGAIN;
}

int pthread_key_delete(pthread_key_t key) {
    if (key >= PTHREAD_KEYS_MAX || !__kos_load32(&key_used[key])) return EINVAL;
    key_destructors[key] = NULL;
    __kos_store32(&key_used[key], 0);
    return 0;
}

void* pthread_getspecific(pthread_key_t key) {
    return key < PTHREAD_KEYS_MAX ? self()->keys[key] : NULL;
}

int pthread_setspecific(pthread_key_t key, const void* value) {
    if (key >= PTHREAD_KEYS_MAX || !__kos_load32(&key_used[key])) return EINVAL;
    self()->keys[key] = (void*)value;
    return 0;
}

// ---- mutexes ------------------------------------------------------------------------
// The lock word is 0 (free), 1 (taken) or 2 (taken, and someone may be
// waiting): unlocking from 2 wakes one waiter (Drepper's "Futexes Are
// Tricky", mutex 3).

static int lock_word(volatile int* l, const struct timespec* abstime) {
    if (__kos_cas32(l, 0, 1) == 0) return 0;
    int c = __kos_load32(l);
    if (c != 2) c = __kos_swap32(l, 2);
    while (c != 0) {
        long long ns = until(abstime, CLOCK_REALTIME);
        if (ns == 0) return ETIMEDOUT;
        __kos_futex_wait(l, 2, ns);
        c = __kos_swap32(l, 2);
    }
    return 0;
}

static void unlock_word(volatile int* l) {
    if (__kos_add32(l, -1) != 1) {
        __kos_store32(l, 0);
        __kos_futex_wake(l, 1);
    }
}

int pthread_mutex_init(pthread_mutex_t* m, const pthread_mutexattr_t* attr) {
    memset((void*)m, 0, sizeof *m);
    m->type = attr ? attr->type : PTHREAD_MUTEX_NORMAL;
    return 0;
}

int pthread_mutex_destroy(pthread_mutex_t* m) {
    return __kos_load32(&m->lock) ? EBUSY : 0;
}

static int mutex_lock(pthread_mutex_t* m, const struct timespec* abstime) {
    if (bad_time(abstime)) return EINVAL;
    if (m->type == PTHREAD_MUTEX_NORMAL) return lock_word(&m->lock, abstime);
    int me = self()->tid;
    if (__kos_load32(&m->owner) == me) {
        if (m->type == PTHREAD_MUTEX_ERRORCHECK) return EDEADLK;
        m->count++;
        return 0;
    }
    int r = lock_word(&m->lock, abstime);
    if (r) return r;
    __kos_store32(&m->owner, me);
    m->count = 1;
    return 0;
}

int pthread_mutex_lock(pthread_mutex_t* m) {
    return mutex_lock(m, NULL);
}

int pthread_mutex_timedlock(pthread_mutex_t* m, const struct timespec* abstime) {
    return mutex_lock(m, abstime);
}

int pthread_mutex_trylock(pthread_mutex_t* m) {
    if (m->type != PTHREAD_MUTEX_NORMAL) {
        int me = self()->tid;
        if (__kos_load32(&m->owner) == me) {
            if (m->type == PTHREAD_MUTEX_ERRORCHECK) return EBUSY;
            m->count++;
            return 0;
        }
        if (__kos_cas32(&m->lock, 0, 1) != 0) return EBUSY;
        __kos_store32(&m->owner, me);
        m->count = 1;
        return 0;
    }
    return __kos_cas32(&m->lock, 0, 1) == 0 ? 0 : EBUSY;
}

int pthread_mutex_unlock(pthread_mutex_t* m) {
    if (m->type != PTHREAD_MUTEX_NORMAL) {
        if (__kos_load32(&m->owner) != self()->tid) return EPERM;
        if (--m->count > 0) return 0;
        __kos_store32(&m->owner, 0);
    }
    unlock_word(&m->lock);
    return 0;
}

int pthread_mutex_consistent(pthread_mutex_t* m) {
    (void)m;
    return EINVAL;
}

int pthread_mutexattr_init(pthread_mutexattr_t* attr) {
    attr->type = PTHREAD_MUTEX_NORMAL;
    attr->pshared = PTHREAD_PROCESS_PRIVATE;
    return 0;
}

int pthread_mutexattr_destroy(pthread_mutexattr_t* attr) {
    (void)attr;
    return 0;
}

int pthread_mutexattr_settype(pthread_mutexattr_t* attr, int type) {
    if (type < PTHREAD_MUTEX_NORMAL || type > PTHREAD_MUTEX_ERRORCHECK) return EINVAL;
    attr->type = type;
    return 0;
}

int pthread_mutexattr_gettype(const pthread_mutexattr_t* attr, int* type) {
    *type = attr->type;
    return 0;
}

int pthread_mutexattr_setpshared(pthread_mutexattr_t* attr, int pshared) {
    if (pshared != PTHREAD_PROCESS_PRIVATE) return EINVAL;
    attr->pshared = pshared;
    return 0;
}

int pthread_mutexattr_getpshared(const pthread_mutexattr_t* attr, int* pshared) {
    *pshared = attr->pshared;
    return 0;
}

int pthread_mutexattr_setprotocol(pthread_mutexattr_t* attr, int protocol) {
    (void)attr, (void)protocol;
    return 0;
}

int pthread_mutexattr_setrobust(pthread_mutexattr_t* attr, int robust) {
    (void)attr, (void)robust;
    return 0;
}

// ---- condition variables -------------------------------------------------------------
// seq goes up with every signal and broadcast; a waiter sleeps on the
// value it saw, so a signal between its unlocking the mutex and sleeping
// isn't lost.

int pthread_cond_init(pthread_cond_t* c, const pthread_condattr_t* attr) {
    c->seq = 0;
    c->clock = attr ? attr->clock : CLOCK_REALTIME;
    return 0;
}

int pthread_cond_destroy(pthread_cond_t* c) {
    (void)c;
    return 0;
}

static int cond_wait(pthread_cond_t* c, pthread_mutex_t* m, const struct timespec* abstime) {
    if (bad_time(abstime)) return EINVAL;
    int seq = __kos_load32(&c->seq);
    long long ns = until(abstime, c->clock);
    if (ns == 0) return ETIMEDOUT;
    // A recursive mutex is let go of entirely, and taken back as deep.
    int depth = m->type == PTHREAD_MUTEX_RECURSIVE ? m->count : 1;
    if (m->type != PTHREAD_MUTEX_NORMAL && __kos_load32(&m->owner) != self()->tid) return EPERM;
    if (m->type == PTHREAD_MUTEX_RECURSIVE) m->count = 1;
    pthread_mutex_unlock(m);
    int r = __kos_futex_wait(&c->seq, seq, ns);
    pthread_mutex_lock(m);
    if (m->type == PTHREAD_MUTEX_RECURSIVE) m->count = depth;
    return r == ETIMEDOUT ? ETIMEDOUT : 0;
}

int pthread_cond_wait(pthread_cond_t* c, pthread_mutex_t* m) {
    return cond_wait(c, m, NULL);
}

int pthread_cond_timedwait(pthread_cond_t* c, pthread_mutex_t* m, const struct timespec* abstime) {
    if (!abstime) return EINVAL;
    return cond_wait(c, m, abstime);
}

int pthread_cond_signal(pthread_cond_t* c) {
    __kos_add32(&c->seq, 1);
    __kos_futex_wake(&c->seq, 1);
    return 0;
}

int pthread_cond_broadcast(pthread_cond_t* c) {
    __kos_add32(&c->seq, 1);
    __kos_futex_wake(&c->seq, INT_MAX);
    return 0;
}

int pthread_condattr_init(pthread_condattr_t* attr) {
    attr->clock = CLOCK_REALTIME;
    attr->pshared = PTHREAD_PROCESS_PRIVATE;
    return 0;
}

int pthread_condattr_destroy(pthread_condattr_t* attr) {
    (void)attr;
    return 0;
}

int pthread_condattr_setclock(pthread_condattr_t* attr, clockid_t clock) {
    if (clock != CLOCK_REALTIME && clock != CLOCK_MONOTONIC) return EINVAL;
    attr->clock = clock;
    return 0;
}

int pthread_condattr_getclock(const pthread_condattr_t* attr, clockid_t* clock) {
    *clock = attr->clock;
    return 0;
}

int pthread_condattr_setpshared(pthread_condattr_t* attr, int pshared) {
    if (pshared != PTHREAD_PROCESS_PRIVATE) return EINVAL;
    attr->pshared = pshared;
    return 0;
}

int pthread_condattr_getpshared(const pthread_condattr_t* attr, int* pshared) {
    *pshared = attr->pshared;
    return 0;
}

// ---- read-write locks ----------------------------------------------------------------

int pthread_rwlock_init(pthread_rwlock_t* l, const pthread_rwlockattr_t* attr) {
    (void)attr;
    memset((void*)l, 0, sizeof *l);
    l->readers_cv.clock = l->writers_cv.clock = CLOCK_REALTIME;
    return 0;
}

int pthread_rwlock_destroy(pthread_rwlock_t* l) {
    return l->readers || l->writer ? EBUSY : 0;
}

static int rdlock(pthread_rwlock_t* l, int try, const struct timespec* abstime) {
    pthread_mutex_lock(&l->lock);
    int r = 0;
    while (l->writer || l->writers_waiting) {
        if (try) {
            r = EBUSY;
            break;
        }
        if ((r = cond_wait(&l->readers_cv, &l->lock, abstime))) break;
    }
    if (!r) l->readers++;
    pthread_mutex_unlock(&l->lock);
    return r;
}

static int wrlock(pthread_rwlock_t* l, int try, const struct timespec* abstime) {
    pthread_mutex_lock(&l->lock);
    int r = 0;
    l->writers_waiting++;
    while (l->writer || l->readers) {
        if (try) {
            r = EBUSY;
            break;
        }
        if ((r = cond_wait(&l->writers_cv, &l->lock, abstime))) break;
    }
    l->writers_waiting--;
    if (!r) l->writer = 1;
    else if (!l->writers_waiting) pthread_cond_broadcast(&l->readers_cv);
    pthread_mutex_unlock(&l->lock);
    return r;
}

int pthread_rwlock_rdlock(pthread_rwlock_t* l) {
    return rdlock(l, 0, NULL);
}

int pthread_rwlock_tryrdlock(pthread_rwlock_t* l) {
    return rdlock(l, 1, NULL);
}

int pthread_rwlock_timedrdlock(pthread_rwlock_t* l, const struct timespec* abstime) {
    return rdlock(l, 0, abstime);
}

int pthread_rwlock_wrlock(pthread_rwlock_t* l) {
    return wrlock(l, 0, NULL);
}

int pthread_rwlock_trywrlock(pthread_rwlock_t* l) {
    return wrlock(l, 1, NULL);
}

int pthread_rwlock_timedwrlock(pthread_rwlock_t* l, const struct timespec* abstime) {
    return wrlock(l, 0, abstime);
}

int pthread_rwlock_unlock(pthread_rwlock_t* l) {
    pthread_mutex_lock(&l->lock);
    if (l->writer) l->writer = 0;
    else if (l->readers) l->readers--;
    if (l->writers_waiting) {
        if (!l->readers) pthread_cond_signal(&l->writers_cv);
    } else {
        pthread_cond_broadcast(&l->readers_cv);
    }
    pthread_mutex_unlock(&l->lock);
    return 0;
}

int pthread_rwlockattr_init(pthread_rwlockattr_t* attr) {
    attr->pshared = PTHREAD_PROCESS_PRIVATE;
    return 0;
}

int pthread_rwlockattr_destroy(pthread_rwlockattr_t* attr) {
    (void)attr;
    return 0;
}

int pthread_rwlockattr_setpshared(pthread_rwlockattr_t* attr, int pshared) {
    if (pshared != PTHREAD_PROCESS_PRIVATE) return EINVAL;
    attr->pshared = pshared;
    return 0;
}

// ---- spinlocks and barriers ----------------------------------------------------------

int pthread_spin_init(pthread_spinlock_t* s, int pshared) {
    (void)pshared;
    *s = 0;
    return 0;
}

int pthread_spin_destroy(pthread_spinlock_t* s) {
    (void)s;
    return 0;
}

int pthread_spin_lock(pthread_spinlock_t* s) {
    // Yields while it spins: the holder may be on this core.
    while (__kos_cas32(s, 0, 1) != 0) sched_yield();
    return 0;
}

int pthread_spin_trylock(pthread_spinlock_t* s) {
    return __kos_cas32(s, 0, 1) == 0 ? 0 : EBUSY;
}

int pthread_spin_unlock(pthread_spinlock_t* s) {
    __kos_store32(s, 0);
    return 0;
}

int pthread_barrier_init(pthread_barrier_t* b, const pthread_barrierattr_t* attr, unsigned count) {
    (void)attr;
    if (count == 0) return EINVAL;
    memset((void*)b, 0, sizeof *b);
    b->cv.clock = CLOCK_REALTIME;
    b->count = count;
    return 0;
}

int pthread_barrier_destroy(pthread_barrier_t* b) {
    return b->waiting ? EBUSY : 0;
}

int pthread_barrier_wait(pthread_barrier_t* b) {
    pthread_mutex_lock(&b->lock);
    unsigned generation = b->generation;
    if (++b->waiting == b->count) {
        b->waiting = 0;
        b->generation++;
        pthread_cond_broadcast(&b->cv);
        pthread_mutex_unlock(&b->lock);
        return PTHREAD_BARRIER_SERIAL_THREAD;
    }
    while (generation == b->generation) cond_wait(&b->cv, &b->lock, NULL);
    pthread_mutex_unlock(&b->lock);
    return 0;
}

int pthread_barrierattr_init(pthread_barrierattr_t* attr) {
    attr->pshared = PTHREAD_PROCESS_PRIVATE;
    return 0;
}

int pthread_barrierattr_destroy(pthread_barrierattr_t* attr) {
    (void)attr;
    return 0;
}

// ---- semaphores ------------------------------------------------------------------------

int sem_init(sem_t* s, int pshared, unsigned value) {
    if (value > SEM_VALUE_MAX) {
        errno = EINVAL;
        return -1;
    }
    if (pshared) {
        errno = ENOSYS;
        return -1;
    }
    s->value = (int)value;
    s->waiters = 0;
    return 0;
}

int sem_destroy(sem_t* s) {
    (void)s;
    return 0;
}

static int sem_take(sem_t* s, int try, const struct timespec* abstime) {
    if (bad_time(abstime)) {
        errno = EINVAL;
        return -1;
    }
    for (;;) {
        int v = __kos_load32(&s->value);
        if (v > 0) {
            if (__kos_cas32(&s->value, v, v - 1) == v) return 0;
            continue;
        }
        if (try) {
            errno = EAGAIN;
            return -1;
        }
        long long ns = until(abstime, CLOCK_REALTIME);
        if (ns == 0) {
            errno = ETIMEDOUT;
            return -1;
        }
        __kos_add32(&s->waiters, 1);
        int r = __kos_futex_wait(&s->value, 0, ns);
        __kos_add32(&s->waiters, -1);
        if (r == EINTR) {
            errno = EINTR;
            return -1;
        }
    }
}

int sem_wait(sem_t* s) {
    return sem_take(s, 0, NULL);
}

int sem_trywait(sem_t* s) {
    return sem_take(s, 1, NULL);
}

int sem_timedwait(sem_t* s, const struct timespec* abstime) {
    return sem_take(s, 0, abstime);
}

int sem_post(sem_t* s) {
    if (__kos_add32(&s->value, 1) == SEM_VALUE_MAX) {
        __kos_add32(&s->value, -1);
        errno = EOVERFLOW;
        return -1;
    }
    if (__kos_load32(&s->waiters)) __kos_futex_wake(&s->value, 1);
    return 0;
}

int sem_getvalue(sem_t* s, int* value) {
    *value = __kos_load32(&s->value);
    return 0;
}

sem_t* sem_open(const char* name, int flags, ...) {
    (void)name, (void)flags;
    errno = ENOSYS;
    return SEM_FAILED;
}

int sem_close(sem_t* s) {
    (void)s;
    errno = ENOSYS;
    return -1;
}

int sem_unlink(const char* name) {
    (void)name;
    errno = ENOSYS;
    return -1;
}

// ---- the library's own lock ------------------------------------------------------------

// For the library's shared state (the environment, atexit handlers,
// spawned children, signal actions). Recursive, so a locked function may
// call another.
static pthread_mutex_t libc_lock = PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP;

void __kos_lock(void) {
    pthread_mutex_lock(&libc_lock);
}

void __kos_unlock(void) {
    pthread_mutex_unlock(&libc_lock);
}
