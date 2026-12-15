#ifndef KOS_V_PTHREAD_H
#define KOS_V_PTHREAD_H

// Just enough of pthreads for V's runtime, which names a few mutexes even
// in a program with no threads. KOS programs have one thread, so locks are
// no-ops; anything that would start a thread fails.

typedef unsigned long pthread_t;
typedef struct { int unused; } pthread_attr_t;
typedef struct { int locked; } pthread_mutex_t;
typedef struct { int unused; } pthread_mutexattr_t;
typedef struct { int unused; } pthread_cond_t;
typedef struct { int unused; } pthread_condattr_t;
typedef struct { int unused; } pthread_rwlock_t;
typedef struct { int unused; } pthread_rwlockattr_t;
typedef int pthread_once_t;
typedef unsigned pthread_key_t;

#define PTHREAD_MUTEX_INITIALIZER {0}
#define PTHREAD_COND_INITIALIZER {0}
#define PTHREAD_RWLOCK_INITIALIZER {0}
#define PTHREAD_ONCE_INIT 0

static inline pthread_t pthread_self(void) { return 1; }
static inline int pthread_equal(pthread_t a, pthread_t b) { return a == b; }
static inline int pthread_mutex_init(pthread_mutex_t* m, const pthread_mutexattr_t* a) { (void)a; m->locked = 0; return 0; }
static inline int pthread_mutex_destroy(pthread_mutex_t* m) { (void)m; return 0; }
static inline int pthread_mutex_lock(pthread_mutex_t* m) { m->locked = 1; return 0; }
static inline int pthread_mutex_trylock(pthread_mutex_t* m) { if (m->locked) return 16; m->locked = 1; return 0; }
static inline int pthread_mutex_unlock(pthread_mutex_t* m) { m->locked = 0; return 0; }
static inline int pthread_mutexattr_init(pthread_mutexattr_t* a) { (void)a; return 0; }
static inline int pthread_mutexattr_destroy(pthread_mutexattr_t* a) { (void)a; return 0; }
static inline int pthread_mutexattr_settype(pthread_mutexattr_t* a, int t) { (void)a; (void)t; return 0; }
static inline int pthread_rwlock_init(pthread_rwlock_t* l, const pthread_rwlockattr_t* a) { (void)l; (void)a; return 0; }
static inline int pthread_rwlock_destroy(pthread_rwlock_t* l) { (void)l; return 0; }
static inline int pthread_rwlock_rdlock(pthread_rwlock_t* l) { (void)l; return 0; }
static inline int pthread_rwlock_wrlock(pthread_rwlock_t* l) { (void)l; return 0; }
static inline int pthread_rwlock_unlock(pthread_rwlock_t* l) { (void)l; return 0; }
static inline int pthread_rwlockattr_init(pthread_rwlockattr_t* a) { (void)a; return 0; }
static inline int pthread_rwlockattr_destroy(pthread_rwlockattr_t* a) { (void)a; return 0; }
static inline int pthread_once(pthread_once_t* o, void (*f)(void)) { if (!*o) { *o = 1; f(); } return 0; }
// No second thread to start (EAGAIN).
static inline int pthread_create(pthread_t* t, const pthread_attr_t* a, void* (*f)(void*), void* arg) { (void)t; (void)a; (void)f; (void)arg; return 11; }
static inline int pthread_join(pthread_t t, void** r) { (void)t; (void)r; return 3; }
static inline int pthread_detach(pthread_t t) { (void)t; return 0; }
static inline int pthread_attr_init(pthread_attr_t* a) { (void)a; return 0; }
static inline int pthread_attr_destroy(pthread_attr_t* a) { (void)a; return 0; }
static inline int pthread_attr_setstacksize(pthread_attr_t* a, unsigned long n) { (void)a; (void)n; return 0; }

#endif
