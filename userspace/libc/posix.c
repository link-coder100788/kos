// The rest of POSIX that sits right on the kernel: sys/mman.h, POSIX
// clocks and sleeping, signal.h, poll.h and sys/select.h, sys/uio.h,
// termios.h and sys/ioctl.h, sys/resource.h, sys/times.h, dlfcn.h,
// sched.h, and unistd.h's odds and ends.

#include "setjmp.h"
#include "ucontext.h"
#include "sys/kos_dl.h"
#include "link.h"
#include "sys/mman.h"
#include "sys/select.h"
#include "sys/uio.h"
#include "sys/ioctl.h"
#include "sys/resource.h"
#include "sys/times.h"
#include "sys/stat.h"
#include "poll.h"
#include "signal.h"
#include "termios.h"
#include "pty.h"
#include "dlfcn.h"
#include "sched.h"
#include "time.h"
#include "unistd.h"
#include "fcntl.h"
#include "stdio.h"
#include "stdlib.h"
#include "string.h"
#include "errno.h"
#include "sys.h"
#include "syslog.h"
#include "syscall.h"
#include <stdarg.h>

// file.c: errno from the kernel's last error (returns -1), and O_NONBLOCK.
int __kos_failed(void);
void __kos_lock(void);
void __kos_unlock(void);
int __kos_nonblocking(int fd);
void __kos_set_nonblocking(int fd, int on);

// What a kernel call returns when it failed, and when a signal stopped it.
#define KFAIL ((uint64_t)-1)
#define KINTR ((uint64_t)-2)

// ---- sys/mman.h -------------------------------------------------------------------

void* mmap(void* addr, size_t len, int prot, int flags, int fd, off_t offset) {
    if (len == 0 || (flags & MAP_FIXED && (unsigned long)addr % 4096)) {
        errno = EINVAL;
        return MAP_FAILED;
    }
    int anon = (flags & MAP_ANONYMOUS) || fd < 0;
    // A file is read into the region, so it must be writable meanwhile.
    int kprot = prot & (PROT_READ | PROT_WRITE | PROT_EXEC);
    uint64_t at = KOS_SVC(4, 8, addr, len, anon ? kprot : (kprot | PROT_READ | PROT_WRITE), (flags & MAP_FIXED) != 0, 0);
    if (at == KFAIL) {
        __kos_failed();
        return MAP_FAILED;
    }
    if (!anon) {
        ssize_t got = pread(fd, (void*)at, len, offset);
        if (got < 0) {
            int e = errno;
            munmap((void*)at, len);
            errno = e;
            return MAP_FAILED;
        }
        if (kprot != (kprot | PROT_READ | PROT_WRITE)) mprotect((void*)at, len, kprot);
    }
    return (void*)at;
}

int munmap(void* addr, size_t len) {
    return KOS_SVC(4, 9, addr, len, 0, 0, 0) == KFAIL ? __kos_failed() : 0;
}

int mprotect(void* addr, size_t len, int prot) {
    return KOS_SVC(4, 10, addr, len, prot, 0, 0) == KFAIL ? __kos_failed() : 0;
}

int madvise(void* addr, size_t len, int advice) {
    if (advice != MADV_DONTNEED && advice != MADV_FREE) return 0;
    return KOS_SVC(4, 11, addr, len, 0, 0, 0) == KFAIL ? __kos_failed() : 0;
}

int posix_madvise(void* addr, size_t len, int advice) {
    return madvise(addr, len, advice) < 0 ? errno : 0;
}

int msync(void* addr, size_t len, int flags) {
    (void)addr, (void)len, (void)flags;
    return 0;
}

int mlock(const void* addr, size_t len) {
    (void)addr, (void)len;
    return 0;
}

int munlock(const void* addr, size_t len) {
    (void)addr, (void)len;
    return 0;
}

// ---- clocks and sleeping --------------------------------------------------------

char* tzname[2] = {"UTC", "UTC"};
long timezone;
int daylight;

void tzset(void) {
    timezone = -utc_offset();
}

static uint64_t monotonic_ns(void) {
    return KOS_SVC(7, 5, 0, 0, 0, 0, 0);
}

int clock_gettime(clockid_t clock, struct timespec* ts) {
    uint64_t ns;
    switch (clock) {
        case CLOCK_REALTIME:
        case CLOCK_REALTIME_COARSE:
            ns = KOS_SVC(7, 6, 0, 0, 0, 0, 0);
            if (ns == KFAIL) {
                errno = EINVAL;
                return -1;
            }
            break;
        case CLOCK_MONOTONIC:
        case CLOCK_MONOTONIC_RAW:
        case CLOCK_MONOTONIC_COARSE:
        case CLOCK_BOOTTIME:
        case CLOCK_PROCESS_CPUTIME_ID:
        case CLOCK_THREAD_CPUTIME_ID:
            ns = monotonic_ns();
            break;
        default:
            errno = EINVAL;
            return -1;
    }
    ts->tv_sec = (time_t)(ns / 1000000000);
    ts->tv_nsec = (long)(ns % 1000000000);
    return 0;
}

int clock_getres(clockid_t clock, struct timespec* res) {
    if (clock < 0 || clock > CLOCK_BOOTTIME) {
        errno = EINVAL;
        return -1;
    }
    if (res) {
        res->tv_sec = 0;
        res->tv_nsec = 1;
    }
    return 0;
}

// Sleeps ns nanoseconds; 0, or the nanoseconds left if a signal came.
static uint64_t sleep_ns(uint64_t ns) {
    uint64_t start = monotonic_ns();
    if (KOS_SVC(7, 7, ns, 0, 0, 0, 0) == 0) return 0;
    uint64_t slept = monotonic_ns() - start;
    return slept >= ns ? 1 : ns - slept;
}

static int timespec_ok(const struct timespec* t) {
    return t && t->tv_sec >= 0 && t->tv_nsec >= 0 && t->tv_nsec < 1000000000;
}

int nanosleep(const struct timespec* req, struct timespec* rem) {
    if (!timespec_ok(req)) {
        errno = EINVAL;
        return -1;
    }
    uint64_t left = sleep_ns((uint64_t)req->tv_sec * 1000000000 + (uint64_t)req->tv_nsec);
    if (left == 0) return 0;
    if (rem) {
        rem->tv_sec = (time_t)(left / 1000000000);
        rem->tv_nsec = (long)(left % 1000000000);
    }
    errno = EINTR;
    return -1;
}

int clock_nanosleep(clockid_t clock, int flags, const struct timespec* req, struct timespec* rem) {
    if (!timespec_ok(req)) return EINVAL;
    struct timespec rel = *req;
    if (flags & TIMER_ABSTIME) {
        struct timespec now;
        if (clock_gettime(clock, &now) < 0) return EINVAL;
        int64_t ns = ((int64_t)req->tv_sec - now.tv_sec) * 1000000000 + (req->tv_nsec - now.tv_nsec);
        if (ns <= 0) return 0;
        rel.tv_sec = (time_t)(ns / 1000000000);
        rel.tv_nsec = (long)(ns % 1000000000);
        rem = NULL;
    }
    return nanosleep(&rel, rem) < 0 ? errno : 0;
}

unsigned int sleep(unsigned int s) {
    uint64_t left = sleep_ns((uint64_t)s * 1000000000);
    return (unsigned int)((left + 999999999) / 1000000000);
}

int usleep(useconds_t us) {
    if (sleep_ns((uint64_t)us * 1000)) {
        errno = EINTR;
        return -1;
    }
    return 0;
}

// ---- timers -----------------------------------------------------------------------
// Timer 0 is ITIMER_REAL (alarm, setitimer); timer_create hands out 1..31.

#define NS 1000000000ULL

// Arms (value 0: disarms) kernel timer id. old[2] = (ns left, interval).
static int timer_set(int id, int sig, uint64_t value, uint64_t interval, uint64_t old[2]) {
    return KOS_SVC(0xd, 32, id, sig, value, interval, old) == KFAIL ? __kos_failed() : 0;
}

static int timer_get(int id, uint64_t out[2]) {
    return KOS_SVC(0xd, 33, id, out, 0, 0, 0) == KFAIL ? __kos_failed() : 0;
}

unsigned int alarm(unsigned int s) {
    uint64_t old[2] = {0, 0};
    timer_set(0, SIGALRM, (uint64_t)s * NS, 0, old);
    // Rounded to the nearest second, but never 0 for an armed one.
    unsigned int left = (unsigned int)((old[0] + NS / 2) / NS);
    return old[0] && !left ? 1 : left;
}

static uint64_t tv_ns(const struct timeval* tv) {
    return (uint64_t)tv->tv_sec * NS + (uint64_t)tv->tv_usec * 1000;
}

static void ns_tv(uint64_t ns, struct timeval* tv) {
    tv->tv_sec = (time_t)(ns / NS);
    tv->tv_usec = (long)(ns % NS / 1000);
}

static int tv_ok(const struct timeval* tv) {
    return tv->tv_sec >= 0 && tv->tv_usec >= 0 && tv->tv_usec < 1000000;
}

int setitimer(int which, const struct itimerval* value, struct itimerval* old) {
    if (which != ITIMER_REAL || !value || !tv_ok(&value->it_value) || !tv_ok(&value->it_interval)) {
        errno = EINVAL;
        return -1;
    }
    uint64_t was[2];
    if (timer_set(0, SIGALRM, tv_ns(&value->it_value), tv_ns(&value->it_interval), was) < 0) return -1;
    if (old) {
        ns_tv(was[0], &old->it_value);
        ns_tv(was[1], &old->it_interval);
    }
    return 0;
}

int getitimer(int which, struct itimerval* value) {
    uint64_t now[2];
    if (which != ITIMER_REAL || !value) {
        errno = EINVAL;
        return -1;
    }
    if (timer_get(0, now) < 0) return -1;
    ns_tv(now[0], &value->it_value);
    ns_tv(now[1], &value->it_interval);
    return 0;
}

#define POSIX_TIMERS 32
// What timer_create made, by timer id.
static struct {
    char used;
    int sig;  // 0: SIGEV_NONE (it runs, but sends nothing)
    clockid_t clock;
} timers[POSIX_TIMERS];

static int timer_id(timer_t t) {
    intptr_t id = (intptr_t)t;
    return id > 0 && id < POSIX_TIMERS && timers[id].used ? (int)id : -1;
}

int timer_create(clockid_t clock, struct sigevent* ev, timer_t* timer) {
    struct timespec ts;
    if (clock_gettime(clock, &ts) < 0) return -1;
    int sig = SIGALRM;
    if (ev) {
        if (ev->sigev_notify == SIGEV_THREAD) {
            errno = ENOTSUP;
            return -1;
        }
        if (ev->sigev_notify == SIGEV_NONE) sig = 0;
        else if (ev->sigev_notify != SIGEV_SIGNAL || ev->sigev_signo <= 0 || ev->sigev_signo >= NSIG) {
            errno = EINVAL;
            return -1;
        } else sig = ev->sigev_signo;
    }
    __kos_lock();
    int id = 1;
    while (id < POSIX_TIMERS && timers[id].used) id++;
    if (id < POSIX_TIMERS) {
        timers[id].used = 1;
        timers[id].sig = sig;
        timers[id].clock = clock;
    }
    __kos_unlock();
    if (id == POSIX_TIMERS) {
        errno = EAGAIN;
        return -1;
    }
    *timer = (timer_t)(intptr_t)id;
    return 0;
}

int timer_delete(timer_t timer) {
    int id = timer_id(timer);
    if (id < 0) {
        errno = EINVAL;
        return -1;
    }
    timer_set(id, SIGALRM, 0, 0, NULL);
    timers[id].used = 0;
    return 0;
}

static uint64_t ts_ns(const struct timespec* ts) {
    return (uint64_t)ts->tv_sec * NS + (uint64_t)ts->tv_nsec;
}

static void ns_ts(uint64_t ns, struct timespec* ts) {
    ts->tv_sec = (time_t)(ns / NS);
    ts->tv_nsec = (long)(ns % NS);
}

int timer_settime(timer_t timer, int flags, const struct itimerspec* value, struct itimerspec* old) {
    int id = timer_id(timer);
    if (id < 0 || !value || !timespec_ok(&value->it_value) || !timespec_ok(&value->it_interval)) {
        errno = EINVAL;
        return -1;
    }
    uint64_t when = ts_ns(&value->it_value), interval = ts_ns(&value->it_interval);
    if ((flags & TIMER_ABSTIME) && when) {
        struct timespec now;
        clock_gettime(timers[id].clock, &now);
        uint64_t n = ts_ns(&now);
        when = when > n ? when - n : 1;  // already passed: due now
    }
    // A SIGEV_NONE timer (sig 0) runs but sends nothing.
    uint64_t was[2];
    if (timer_set(id, timers[id].sig, when, interval, was) < 0) return -1;
    if (old) {
        ns_ts(was[0], &old->it_value);
        ns_ts(was[1], &old->it_interval);
    }
    return 0;
}

int timer_gettime(timer_t timer, struct itimerspec* value) {
    int id = timer_id(timer);
    uint64_t now[2];
    if (id < 0 || !value) {
        errno = EINVAL;
        return -1;
    }
    if (timer_get(id, now) < 0) return -1;
    ns_ts(now[0], &value->it_value);
    ns_ts(now[1], &value->it_interval);
    return 0;
}

int timer_getoverrun(timer_t timer) {
    if (timer_id(timer) < 0) {
        errno = EINVAL;
        return -1;
    }
    return 0;
}

clock_t times(struct tms* buf) {
    clock_t ticks = (clock_t)(monotonic_ns() / 10000000);
    if (buf) {
        buf->tms_utime = buf->tms_stime = clock() / (CLOCKS_PER_SEC / 100);
        buf->tms_cutime = buf->tms_cstime = 0;
    }
    return ticks;
}

// ---- signals ----------------------------------------------------------------------

static struct sigaction actions[NSIG];

static int sig_ok(int sig) {
    return sig > 0 && sig < NSIG;
}

static void sync_kernel(void);

// The kernel calls this, on the handler's stack, to run sig's handler:
// info is what it says about the signal (for a fault, si_addr and
// si_code), uc the interrupted registers, which SIG_RETURN puts back (as
// the handler left them).
static void dispatch(int sig, siginfo_t* info, ucontext_t* uc) {
    struct sigaction a = actions[sig];
    if (a.sa_flags & SA_RESETHAND) {
        actions[sig].sa_handler = SIG_DFL;
        actions[sig].sa_flags &= ~SA_SIGINFO;
        // At once: a fault that happens again must end the program, not
        // come back here.
        sync_kernel();
    }
    // The kernel blocked sig; sa_mask joins it, and SA_NODEFER lifts it.
    if (a.sa_mask) KOS_SVC(0xd, 17, SIG_BLOCK, a.sa_mask, 0, 0, 0);
    if (a.sa_flags & SA_NODEFER) KOS_SVC(0xd, 17, SIG_UNBLOCK, 1UL << sig, 0, 0, 0);
    // The handler's errno doesn't leak into the code it interrupted.
    int saved = errno;
    if (a.sa_flags & SA_SIGINFO) {
        if (a.sa_sigaction) a.sa_sigaction(sig, info, uc);
    } else if (a.sa_handler != SIG_DFL && a.sa_handler != SIG_IGN) {
        a.sa_handler(sig);
    }
    errno = saved;
    KOS_SVC(0xd, 18, uc, 0, 0, 0, 0);
    for (;;) {}  // SIG_RETURN doesn't come back here
}

// Tells the kernel which signals have handlers, which are ignored, and
// which handlers run on the alternate stack (SA_ONSTACK).
static void sync_kernel(void) {
    unsigned long handled = 0, ignored = 0, onstack = 0;
    for (int i = 1; i < NSIG; i++) {
        int has_handler = actions[i].sa_flags & SA_SIGINFO ? actions[i].sa_sigaction != NULL
                                                           : actions[i].sa_handler != SIG_DFL && actions[i].sa_handler != SIG_IGN;
        if (has_handler) handled |= 1UL << i;
        else if (!(actions[i].sa_flags & SA_SIGINFO) && actions[i].sa_handler == SIG_IGN) ignored |= 1UL << i;
        if (has_handler && actions[i].sa_flags & SA_ONSTACK) onstack |= 1UL << i;
    }
    // 0x55437478: this dispatcher takes a siginfo_t and a ucontext_t (the
    // kernel's SIG_ABI_UCONTEXT), and fault signals.
    KOS_SVC(0xd, 16, dispatch, handled, ignored, onstack, 0x55437478);
}

int sigaltstack(const stack_t* ss, stack_t* old) {
    if (ss && !(ss->ss_flags & SS_DISABLE) && ss->ss_size < MINSIGSTKSZ) {
        errno = ENOMEM;
        return -1;
    }
    if (KOS_SVC(0xd, 43, ss, old, 0, 0, 0) == KFAIL) {
        const char* why = last_error();
        errno = strstr(why, "alternate stack") ? EPERM : strstr(why, "small") ? ENOMEM : EFAULT;
        return -1;
    }
    return 0;
}

int sigaction(int sig, const struct sigaction* act, struct sigaction* old) {
    if (!sig_ok(sig) || (act && (sig == SIGKILL || sig == SIGSTOP))) {
        errno = EINVAL;
        return -1;
    }
    __kos_lock();
    if (old) *old = actions[sig];
    if (act) {
        actions[sig] = *act;
        sync_kernel();
    }
    __kos_unlock();
    return 0;
}

sighandler_t signal(int sig, sighandler_t handler) {
    struct sigaction act, old;
    memset(&act, 0, sizeof act);
    act.sa_handler = handler;
    act.sa_flags = SA_RESTART;
    if (sigaction(sig, &act, &old) < 0) return SIG_ERR;
    return old.sa_flags & SA_SIGINFO ? (sighandler_t)(void*)old.sa_sigaction : old.sa_handler;
}

int kill(pid_t pid, int sig) {
    if (sig < 0 || sig >= NSIG) {
        errno = EINVAL;
        return -1;
    }
    if (pid == -1) pid = getpid();
    // 0: the caller's process group; -n: group n.
    if (pid <= 0) return KOS_SVC(0xd, 38, -pid, sig, 0, 0, 0) == KFAIL ? __kos_failed() : 0;
    return KOS_SVC(0xd, 15, pid, sig, 0, 0, 0) == KFAIL ? __kos_failed() : 0;
}

int killpg(pid_t pgrp, int sig) {
    if (pgrp < 0) {
        errno = EINVAL;
        return -1;
    }
    return kill(-pgrp, sig);
}

int raise(int sig) {
    return kill(getpid(), sig);
}

int sigprocmask(int how, const sigset_t* set, sigset_t* old) {
    if (how < SIG_BLOCK || how > SIG_SETMASK) {
        errno = EINVAL;
        return -1;
    }
    uint64_t was = set ? KOS_SVC(0xd, 17, how, *set, 0, 0, 0) : KOS_SVC(0xd, 17, 3, 0, 0, 0, 0);
    if (was == KFAIL) return __kos_failed();
    if (old) *old = (sigset_t)was;
    return 0;
}

int pthread_sigmask(int how, const sigset_t* set, sigset_t* old) {
    return sigprocmask(how, set, old) < 0 ? errno : 0;
}

int sigpending(sigset_t* set) {
    *set = (sigset_t)KOS_SVC(0xd, 19, 0, 0, 0, 0, 0);
    return 0;
}

int sigsuspend(const sigset_t* mask) {
    KOS_SVC(0xd, 20, *mask, 0, 0, 0, 0);
    errno = EINTR;
    return -1;
}

int sigwait(const sigset_t* set, int* sig) {
    uint64_t got = KOS_SVC(0xd, 28, *set, 0, 0, 0, 0);
    if (got == KFAIL) return __kos_failed() < 0 ? errno : EINTR;
    *sig = (int)got;
    return 0;
}

int pause(void) {
    sigset_t now;
    sigprocmask(SIG_BLOCK, NULL, &now);
    return sigsuspend(&now);
}

int sigemptyset(sigset_t* set) {
    *set = 0;
    return 0;
}

int sigfillset(sigset_t* set) {
    *set = ~0UL & ((1UL << NSIG) - 2);
    return 0;
}

int sigaddset(sigset_t* set, int sig) {
    if (!sig_ok(sig)) {
        errno = EINVAL;
        return -1;
    }
    *set |= 1UL << sig;
    return 0;
}

int sigdelset(sigset_t* set, int sig) {
    if (!sig_ok(sig)) {
        errno = EINVAL;
        return -1;
    }
    *set &= ~(1UL << sig);
    return 0;
}

int sigismember(const sigset_t* set, int sig) {
    if (!sig_ok(sig)) {
        errno = EINVAL;
        return -1;
    }
    return (*set >> sig) & 1;
}

char* strsignal(int sig) {
    static char* const names[NSIG] = {
        "Unknown signal", "Hangup", "Interrupt", "Quit", "Illegal instruction", "Trace trap",
        "Aborted", "Bus error", "Floating point exception", "Killed", "User defined signal 1",
        "Segmentation fault", "User defined signal 2", "Broken pipe", "Alarm clock", "Terminated",
        "Stack fault", "Child exited", "Continued", "Stopped (signal)", "Stopped", "Stopped (tty input)",
        "Stopped (tty output)", "Urgent I/O condition", "CPU time limit exceeded",
        "File size limit exceeded", "Virtual timer expired", "Profiling timer expired",
        "Window changed", "I/O possible", "Power failure", "Bad system call",
    };
    return sig > 0 && sig < NSIG ? names[sig] : names[0];
}

void psignal(int sig, const char* prefix) {
    if (prefix && *prefix) fprintf(stderr, "%s: %s\n", prefix, strsignal(sig));
    else fprintf(stderr, "%s\n", strsignal(sig));
}

// ---- poll and select ----------------------------------------------------------------

int poll(struct pollfd* fds, nfds_t n, int timeout) {
    if (n > 1024) {
        errno = EINVAL;
        return -1;
    }
    uint64_t r = KOS_SVC(0x11, 18, fds, n, (long)timeout, 0, 0);
    if (r == KINTR) {
        errno = EINTR;
        return -1;
    }
    if (r == KFAIL) return __kos_failed();
    return (int)r;
}

int select(int n, fd_set* rd, fd_set* wr, fd_set* ex, struct timeval* timeout) {
    if (n < 0 || n > FD_SETSIZE || (timeout && (timeout->tv_sec < 0 || timeout->tv_usec < 0))) {
        errno = EINVAL;
        return -1;
    }
    struct pollfd fds[FD_SETSIZE];
    int count = 0;
    for (int fd = 0; fd < n; fd++) {
        short events = 0;
        if (rd && FD_ISSET(fd, rd)) events |= POLLIN;
        if (wr && FD_ISSET(fd, wr)) events |= POLLOUT;
        if (ex && FD_ISSET(fd, ex)) events |= POLLPRI;
        if (!events) continue;
        fds[count].fd = fd;
        fds[count].events = events;
        fds[count].revents = 0;
        count++;
    }
    int ms = timeout ? (int)(timeout->tv_sec * 1000 + (timeout->tv_usec + 999) / 1000) : -1;
    int r = poll(fds, (nfds_t)count, ms);
    if (r < 0) return -1;
    for (int i = 0; i < count; i++)
        if (fds[i].revents & POLLNVAL) {
            errno = EBADF;
            return -1;
        }
    if (rd) FD_ZERO(rd);
    if (wr) FD_ZERO(wr);
    if (ex) FD_ZERO(ex);
    int ready = 0;
    for (int i = 0; i < count; i++) {
        short re = fds[i].revents;
        int fd = fds[i].fd;
        if (rd && (fds[i].events & POLLIN) && (re & (POLLIN | POLLHUP | POLLERR))) FD_SET(fd, rd), ready++;
        if (wr && (fds[i].events & POLLOUT) && (re & (POLLOUT | POLLERR))) FD_SET(fd, wr), ready++;
        if (ex && (fds[i].events & POLLPRI) && (re & POLLPRI)) FD_SET(fd, ex), ready++;
    }
    if (timeout) timeout->tv_sec = 0, timeout->tv_usec = 0;
    return ready;
}

int pselect(int n, fd_set* rd, fd_set* wr, fd_set* ex, const struct timespec* timeout, const sigset_t* sigmask) {
    struct timeval tv, *tvp = NULL;
    if (timeout) {
        tv.tv_sec = timeout->tv_sec;
        tv.tv_usec = (timeout->tv_nsec + 999) / 1000;
        tvp = &tv;
    }
    sigset_t old;
    if (sigmask) sigprocmask(SIG_SETMASK, sigmask, &old);
    int r = select(n, rd, wr, ex, tvp);
    if (sigmask) {
        int e = errno;
        sigprocmask(SIG_SETMASK, &old, NULL);
        errno = e;
    }
    return r;
}

// ---- sys/uio.h, and more file calls ----------------------------------------------

ssize_t readv(int fd, const struct iovec* iov, int n) {
    ssize_t total = 0;
    for (int i = 0; i < n; i++) {
        if (iov[i].iov_len == 0) continue;
        ssize_t got = read(fd, iov[i].iov_base, iov[i].iov_len);
        if (got < 0) return total ? total : -1;
        total += got;
        if ((size_t)got < iov[i].iov_len) break;
    }
    return total;
}

ssize_t writev(int fd, const struct iovec* iov, int n) {
    if (n < 0 || n > IOV_MAX) {
        errno = EINVAL;
        return -1;
    }
    // One write when it fits a small buffer, so a datagram or a pipe gets
    // it in one piece.
    size_t len = 0;
    for (int i = 0; i < n; i++) len += iov[i].iov_len;
    if (len <= 4096) {
        char buf[4096];
        size_t at = 0;
        for (int i = 0; i < n; i++) {
            memcpy(buf + at, iov[i].iov_base, iov[i].iov_len);
            at += iov[i].iov_len;
        }
        return write(fd, buf, len);
    }
    ssize_t total = 0;
    for (int i = 0; i < n; i++) {
        if (iov[i].iov_len == 0) continue;
        ssize_t done = write(fd, iov[i].iov_base, iov[i].iov_len);
        if (done < 0) return total ? total : -1;
        total += done;
        if ((size_t)done < iov[i].iov_len) break;
    }
    return total;
}

ssize_t pread(int fd, void* buf, size_t n, off_t offset) {
    off_t was = lseek(fd, 0, SEEK_CUR);
    if (was < 0 || lseek(fd, offset, SEEK_SET) < 0) return -1;
    ssize_t got = read(fd, buf, n);
    int e = errno;
    lseek(fd, was, SEEK_SET);
    errno = e;
    return got;
}

ssize_t pwrite(int fd, const void* buf, size_t n, off_t offset) {
    off_t was = lseek(fd, 0, SEEK_CUR);
    if (was < 0 || lseek(fd, offset, SEEK_SET) < 0) return -1;
    ssize_t done = write(fd, buf, n);
    int e = errno;
    lseek(fd, was, SEEK_SET);
    errno = e;
    return done;
}

int __kos_set_cloexec(int fd, int on);

int pipe2(int fds[2], int flags) {
    if (pipe(fds) < 0) return -1;
    if (flags & O_NONBLOCK) {
        __kos_set_nonblocking(fds[0], 1);
        __kos_set_nonblocking(fds[1], 1);
    }
    if (flags & O_CLOEXEC) {
        __kos_set_cloexec(fds[0], 1);
        __kos_set_cloexec(fds[1], 1);
    }
    return 0;
}

int fsync(int fd) {
    // Writing back happens when the last descriptor closes, so close a copy.
    int copy = dup(fd);
    if (copy < 0) return -1;
    return close(copy);
}

int fdatasync(int fd) {
    return fsync(fd);
}

void sync(void) {}

int ftruncate(int fd, off_t length) {
    if (length < 0) {
        errno = EINVAL;
        return -1;
    }
    return KOS_SVC(0x11, 20, fd, length, 0, 0, 0) == KFAIL ? __kos_failed() : 0;
}

int truncate(const char* path, off_t length) {
    int fd = open(path, O_WRONLY);
    if (fd < 0) return -1;
    int r = ftruncate(fd, length);
    int e = errno;
    if (close(fd) < 0 && r == 0) return -1;
    errno = e;
    return r;
}

ssize_t readlink(const char* path, char* buf, size_t size) {
    // /proc/self/exe: the file this program was loaded from (the kernel
    // knows; there's no /proc), which programs use to find themselves.
    if (path && (!strcmp(path, "/proc/self/exe") || !strcmp(path, "/proc/curproc/file"))) {
        char exe[512];
        long n = (long)KOS_SVC(0xd, 42, exe, sizeof exe, 0, 0, 0);
        if (n <= 0 || n > (long)sizeof exe) {
            errno = ENOENT;
            return -1;
        }
        size_t copy = (size_t)n < size ? (size_t)n : size;
        memcpy(buf, exe, copy);
        return (ssize_t)copy;
    }
    struct stat st;
    if (stat(path, &st) < 0) return -1;
    errno = EINVAL;
    return -1;
}

int link(const char* from, const char* to) {
    (void)from, (void)to;
    errno = ENOSYS;
    return -1;
}

int symlink(const char* from, const char* to) {
    (void)from, (void)to;
    errno = ENOSYS;
    return -1;
}

int chown(const char* path, uid_t owner, gid_t group) {
    (void)group;
    if (owner == (uid_t)-1) return 0;
    if (fs_chown(path, owner) < 0) return __kos_failed();
    return 0;
}

int lchown(const char* path, uid_t owner, gid_t group) {
    return chown(path, owner, group);
}

int fchown(int fd, uid_t owner, gid_t group) {
    (void)fd, (void)owner, (void)group;
    return 0;
}

// ---- termios.h and sys/ioctl.h -----------------------------------------------------

// The console's settings live in the kernel (kernel/src/tty.rs), shared by
// every program that reads it, as on Unix.

static int tty_check(int fd) {
    if (isatty(fd)) return 0;
    if (errno != EBADF) errno = ENOTTY;
    return -1;
}

int tcgetattr(int fd, struct termios* t) {
    if (tty_check(fd) < 0) return -1;
    return KOS_SVC(0x11, 21, fd, t, 0, 0, 0) == KFAIL ? __kos_failed() : 0;
}

int tcsetattr(int fd, int when, const struct termios* t) {
    if (tty_check(fd) < 0) return -1;
    if (when < TCSANOW || when > TCSAFLUSH) {
        errno = EINVAL;
        return -1;
    }
    return KOS_SVC(0x11, 22, fd, t, when == TCSAFLUSH, 0, 0) == KFAIL ? __kos_failed() : 0;
}

int tcflush(int fd, int queue) {
    if (tty_check(fd) < 0) return -1;
    if (queue == TCOFLUSH) return 0;
    return KOS_SVC(0x11, 23, fd, 0, 0, 0, 0) == KFAIL ? __kos_failed() : 0;
}

char* getpass(const char* prompt) {
    static char line[256];
    struct termios old, quiet;
    int tty = tcgetattr(0, &old) == 0;
    if (tty) {
        quiet = old;
        quiet.c_lflag &= ~ECHO;
        quiet.c_lflag |= ICANON;
        tcsetattr(0, TCSAFLUSH, &quiet);
    }
    fflush(stdout);
    write(2, prompt, strlen(prompt));
    long n = readln(line, sizeof line - 1);
    line[n < 0 ? 0 : n] = '\0';
    if (tty) tcsetattr(0, TCSANOW, &old);
    return line;
}

int tcdrain(int fd) {
    return tty_check(fd);
}

int tcflow(int fd, int action) {
    (void)action;
    return tty_check(fd);
}

int tcsendbreak(int fd, int duration) {
    (void)duration;
    return tty_check(fd);
}

// A terminal's other settings (the kernel's TTY_CTL ops).
static long tty_ctl(int fd, long op, long arg) {
    if (tty_check(fd) < 0) return -1;
    uint64_t r = KOS_SVC(0x11, 30, fd, op, arg, 0, 0);
    return r == KFAIL ? __kos_failed() : (long)r;
}

pid_t tcgetpgrp(int fd) {
    return (pid_t)tty_ctl(fd, 2, 0);
}

int tcsetpgrp(int fd, pid_t pgrp) {
    return tty_ctl(fd, 3, pgrp) < 0 ? -1 : 0;
}

void cfmakeraw(struct termios* t) {
    t->c_iflag &= ~(IGNBRK | BRKINT | PARMRK | ISTRIP | INLCR | IGNCR | ICRNL | IXON);
    t->c_oflag &= ~OPOST;
    t->c_lflag &= ~(ECHO | ECHONL | ICANON | ISIG | IEXTEN);
    t->c_cflag &= ~(CSIZE | PARENB);
    t->c_cflag |= CS8;
    t->c_cc[VMIN] = 1;
    t->c_cc[VTIME] = 0;
}

speed_t cfgetispeed(const struct termios* t) {
    return t->c_ispeed;
}

speed_t cfgetospeed(const struct termios* t) {
    return t->c_ospeed;
}

int cfsetispeed(struct termios* t, speed_t speed) {
    t->c_ispeed = speed;
    return 0;
}

int cfsetospeed(struct termios* t, speed_t speed) {
    t->c_ospeed = speed;
    return 0;
}

int cfsetspeed(struct termios* t, speed_t speed) {
    t->c_ispeed = t->c_ospeed = speed;
    return 0;
}

int ioctl(int fd, unsigned long request, ...) {
    va_list ap;
    va_start(ap, request);
    void* arg = va_arg(ap, void*);
    va_end(ap);
    struct stat st;
    if (fstat(fd, &st) < 0) return -1;
    switch (request) {
        case TIOCGWINSZ:
            return tty_ctl(fd, 0, (long)arg) < 0 ? -1 : 0;
        case TIOCSWINSZ:
            return tty_ctl(fd, 1, (long)arg) < 0 ? -1 : 0;
        case TIOCSCTTY:
            return tty_ctl(fd, 4, 0) < 0 ? -1 : 0;
        case TIOCNOTTY:
            return tty_check(fd);
        case TIOCGPGRP: {
            long pg = tty_ctl(fd, 2, 0);
            if (pg < 0) return -1;
            *(pid_t*)arg = (pid_t)pg;
            return 0;
        }
        case TIOCSPGRP:
            return tcsetpgrp(fd, *(pid_t*)arg);
        case TCGETS:
            return tcgetattr(fd, arg);
        case TCSETS:
            return tcsetattr(fd, TCSANOW, arg);
        case FIONBIO:
            __kos_set_nonblocking(fd, *(int*)arg);
            return 0;
        case FIONREAD:
            *(int*)arg = S_ISREG(st.st_mode) ? 1 : 0;
            return 0;
        case FIOCLEX:
        case FIONCLEX:
            return 0;
        default:
            errno = ENOTTY;
            return -1;
    }
}

char* ttyname(int fd) {
    static char name[32];
    return ttyname_r(fd, name, sizeof name) == 0 ? name : NULL;
}

int ttyname_r(int fd, char* buf, size_t size) {
    if (tty_check(fd) < 0) return errno;
    char name[32];
    uint64_t n = KOS_SVC(0x11, 30, fd, 5, 0, 0, 0);
    if (n == KFAIL) strcpy(name, "/dev/console");
    else snprintf(name, sizeof name, "/dev/pts/%lu", (unsigned long)n);
    if (size <= strlen(name)) return ERANGE;
    strcpy(buf, name);
    return 0;
}

// ---- users, groups, sessions ---------------------------------------------------

uid_t geteuid(void) {
    return (uid_t)getuid();
}

gid_t getgid(void) {
    return (gid_t)getuid();
}

gid_t getegid(void) {
    return (gid_t)getuid();
}

int getgroups(int size, gid_t list[]) {
    if (size == 0) return 1;
    list[0] = getgid();
    return 1;
}

// Process groups and sessions, named by their leaders' ids, as on Unix.
static long id_call(long sub, long a, long b) {
    uint64_t r = KOS_SVC(0xd, sub, a, b, 0, 0, 0);
    return r == KFAIL ? __kos_failed() : (long)r;
}

pid_t getpgrp(void) {
    return (pid_t)id_call(35, 0, 0);
}

pid_t getpgid(pid_t pid) {
    return (pid_t)id_call(35, pid, 0);
}

int setpgid(pid_t pid, pid_t pgid) {
    if (pgid < 0) {
        errno = EINVAL;
        return -1;
    }
    return id_call(34, pid, pgid) < 0 ? -1 : 0;
}

int setpgrp(void) {
    return setpgid(0, 0);
}

pid_t getsid(pid_t pid) {
    return (pid_t)id_call(37, pid, 0);
}

pid_t setsid(void) {
    return (pid_t)id_call(36, 0, 0);
}

// ---- pseudo-terminals (pty.h) -----------------------------------------------------

int openpty(int* master, int* slave, char* name, const struct termios* t, const struct winsize* w) {
    int fds[2];
    if (KOS_SVC(0x11, 29, fds, 0, 0, 0, 0) == KFAIL) return __kos_failed();
    *master = fds[0];
    *slave = fds[1];
    if (name) ttyname_r(fds[1], name, 32);
    if (t) tcsetattr(fds[1], TCSANOW, t);
    if (w) ioctl(fds[1], TIOCSWINSZ, w);
    return 0;
}

int login_tty(int fd) {
    if (setsid() < 0 && getsid(0) != getpid()) return -1;
    if (ioctl(fd, TIOCSCTTY, 0) < 0) return -1;
    for (int i = 0; i < 3; i++)
        if (dup2(fd, i) < 0) return -1;
    if (fd > 2) close(fd);
    return 0;
}

pid_t forkpty(int* master, char* name, const struct termios* t, const struct winsize* w) {
    int m, s;
    if (openpty(&m, &s, name, t, w) < 0) return -1;
    pid_t pid = fork();
    if (pid < 0) {
        close(m);
        close(s);
        return -1;
    }
    if (pid == 0) {
        close(m);
        if (login_tty(s) < 0) _exit(1);
        return 0;
    }
    close(s);
    *master = m;
    return pid;
}

int setuid(uid_t uid) {
    if ((long)uid == getuid()) return 0;
    if (set_uid(uid) < 0) {
        errno = EPERM;
        return -1;
    }
    return 0;
}

int seteuid(uid_t uid) {
    return setuid(uid);
}

int setgid(gid_t gid) {
    (void)gid;
    return 0;
}

int setegid(gid_t gid) {
    (void)gid;
    return 0;
}

int getlogin_r(char* buf, size_t size) {
    long n = user_name(getuid(), buf, size);
    if (n < 0) return ENOENT;
    if ((size_t)n >= size) return ERANGE;
    buf[n] = 0;
    return 0;
}

char* getlogin(void) {
    static char name[64];
    return getlogin_r(name, sizeof name) == 0 ? name : NULL;
}

long gethostid(void) {
    return 0;
}

int gethostname(char* name, size_t size) {
    struct utsname u;
    if (uname(&u) < 0) {
        errno = EFAULT;
        return -1;
    }
    size_t n = strlen(u.nodename);
    if (n >= size) {
        errno = ENAMETOOLONG;
        return -1;
    }
    memcpy(name, u.nodename, n + 1);
    return 0;
}

int nice(int inc) {
    (void)inc;
    return 0;
}

int getpriority(int which, id_t who) {
    (void)which, (void)who;
    return 0;
}

int setpriority(int which, id_t who, int prio) {
    (void)which, (void)who, (void)prio;
    return 0;
}

// ---- system values -------------------------------------------------------------------

// How many cores run programs: what a program's threads can spread over.
static long cores(void) {
    return (long)KOS_SVC(0xd, 29, 0, 0, 0, 0, 0);
}

long sysconf(int name) {
    switch (name) {
        case _SC_ARG_MAX: return 131072;
        case _SC_CHILD_MAX: return 255;
        case _SC_CLK_TCK: return 100;
        case _SC_NGROUPS_MAX: return 1;
        case _SC_OPEN_MAX: return 64;
        case _SC_PAGESIZE: return 4096;
        case _SC_NPROCESSORS_CONF:
        case _SC_NPROCESSORS_ONLN: return cores();
        case _SC_PHYS_PAGES: return (long)(mem_total() / 4096);
        case _SC_AVPHYS_PAGES: return (long)(mem_free() / 4096);
        case _SC_HOST_NAME_MAX: return 64;
        case _SC_LOGIN_NAME_MAX: return 64;
        case _SC_LINE_MAX: return 2048;
        case _SC_IOV_MAX: return IOV_MAX;
        case _SC_GETPW_R_SIZE_MAX:
        case _SC_GETGR_R_SIZE_MAX: return 1024;
        case _SC_TTY_NAME_MAX: return 32;
        case _SC_SYMLOOP_MAX: return 0;
        case _SC_THREADS: return 200809L;
        case _SC_MONOTONIC_CLOCK: return 200809L;
        default: errno = EINVAL; return -1;
    }
}

long pathconf(const char* path, int name) {
    (void)path;
    switch (name) {
        case _PC_NAME_MAX: return 255;
        case _PC_PATH_MAX: return 4096;
        case _PC_PIPE_BUF: return 4096;
        default: errno = EINVAL; return -1;
    }
}

long fpathconf(int fd, int name) {
    (void)fd;
    return pathconf("/", name);
}

int getpagesize(void) {
    return 4096;
}

static struct rlimit limits[RLIM_NLIMITS];

int getrlimit(int resource, struct rlimit* limit) {
    if (resource < 0 || resource >= RLIM_NLIMITS) {
        errno = EINVAL;
        return -1;
    }
    struct rlimit l = {RLIM_INFINITY, RLIM_INFINITY};
    if (resource == RLIMIT_NOFILE) l.rlim_cur = l.rlim_max = 64;
    if (resource == RLIMIT_STACK) l.rlim_cur = l.rlim_max = 8 * 1024 * 1024;
    if (limits[resource].rlim_max) l = limits[resource];
    *limit = l;
    return 0;
}

int setrlimit(int resource, const struct rlimit* limit) {
    if (resource < 0 || resource >= RLIM_NLIMITS || limit->rlim_cur > limit->rlim_max) {
        errno = EINVAL;
        return -1;
    }
    struct rlimit now;
    getrlimit(resource, &now);
    if (limit->rlim_max > now.rlim_max) {
        errno = EPERM;
        return -1;
    }
    limits[resource] = *limit;
    return 0;
}

int getrusage(int who, struct rusage* usage) {
    if (who != RUSAGE_SELF && who != RUSAGE_CHILDREN && who != RUSAGE_THREAD) {
        errno = EINVAL;
        return -1;
    }
    memset(usage, 0, sizeof *usage);
    if (who != RUSAGE_CHILDREN) {
        clock_t c = clock();
        usage->ru_utime.tv_sec = c / CLOCKS_PER_SEC;
        usage->ru_utime.tv_usec = c % CLOCKS_PER_SEC;
        usage->ru_maxrss = (long)((mem_total() - mem_free()) / 1024);
    }
    return 0;
}

int sched_yield(void) {
    yield();
    return 0;
}

int sched_getcpu(void) {
    return 0;
}

// ---- dlfcn.h ---------------------------------------------------------------------------
// All of it is the dynamic linker's (/.kos/lib/ld.so, userspace/ld), which
// points __kos_dl at its API when it starts a dynamically linked program.
// A static program has no linker: dlopen fails there, except dlopen(NULL),
// whose handle finds nothing.

const struct kos_dl_api* __kos_dl;

static const char* dl_error;
static int self_handle;

void* dlopen(const char* path, int flags) {
    if (__kos_dl) return __kos_dl->open(path, flags);
    if (!path) return &self_handle;
    dl_error = "this program is statically linked, so it can't load libraries (link it with libc.dylib)";
    return NULL;
}

void* dlsym(void* handle, const char* name) {
    if (__kos_dl) return __kos_dl->sym(handle, name, __builtin_return_address(0));
    (void)handle, (void)name;
    dl_error = "symbol not found (this program is statically linked)";
    return NULL;
}

int dlclose(void* handle) {
    if (__kos_dl) return __kos_dl->close(handle);
    (void)handle;
    return 0;
}

char* dlerror(void) {
    if (__kos_dl) return __kos_dl->error();
    const char* e = dl_error;
    dl_error = NULL;
    return (char*)e;
}

int dladdr(const void* addr, Dl_info* info) {
    if (__kos_dl) return __kos_dl->addr(addr, info);
    (void)addr, (void)info;
    return 0;
}

int dlinfo(void* handle, int request, void* arg) {
    if (request != RTLD_DI_LINKMAP) {
        dl_error = "dlinfo: only RTLD_DI_LINKMAP is supported";
        return -1;
    }
    if (!__kos_dl || __kos_dl->version < 2) {
        dl_error = "dlinfo: this program is statically linked";
        return -1;
    }
    void* lm = __kos_dl->linkmap(handle);
    if (!lm) return -1;
    *(void**)arg = lm;
    return 0;
}

int dl_iterate_phdr(int (*fn)(struct dl_phdr_info* info, size_t size, void* data), void* data) {
    if (__kos_dl) return __kos_dl->iterate((int (*)(void*, size_t, void*))fn, data);
    (void)fn, (void)data;
    return 0;
}

// ---- getopt ---------------------------------------------------------------------------

char* optarg;
int optind = 1, opterr = 1, optopt;

int getopt(int argc, char* const argv[], const char* options) {
    static int at = 1;  // where in argv[optind] the next letter is
    optarg = NULL;
    if (optind >= argc || !argv[optind] || argv[optind][0] != '-' || !argv[optind][1]) return -1;
    if (!strcmp(argv[optind], "--")) {
        optind++;
        return -1;
    }
    int c = argv[optind][at++];
    const char* spec = c == ':' ? NULL : strchr(options, c);
    int quiet = options[0] == ':';
    if (!spec) {
        optopt = c;
        if (opterr && !quiet) fprintf(stderr, "%s: unknown option -%c\n", argv[0], c);
        if (!argv[optind][at]) optind++, at = 1;
        return '?';
    }
    if (spec[1] == ':') {
        if (argv[optind][at]) {
            optarg = &argv[optind][at];
        } else if (optind + 1 < argc) {
            optarg = argv[++optind];
        } else {
            optopt = c;
            optind++, at = 1;
            if (opterr && !quiet) fprintf(stderr, "%s: option -%c needs an argument\n", argv[0], c);
            return quiet ? ':' : '?';
        }
        optind++, at = 1;
    } else if (!argv[optind][at]) {
        optind++, at = 1;
    }
    return c;
}

// ---- pwd.h and grp.h --------------------------------------------------------------

#include "pwd.h"
#include "grp.h"
#include "langinfo.h"

// Fills *pw for account uid (whose name is `name`), with its strings in
// buf. 0, or ERANGE.
static int fill_passwd(uid_t uid, const char* name, struct passwd* pw, char* buf, size_t size) {
    char home[96];
    if (uid == 0) strcpy(home, "/");
    else snprintf(home, sizeof home, "/home/%s", name);
    size_t need = strlen(name) + 1 + 2 + 1 + strlen(home) + 1 + sizeof "/bin/ksh";
    if (need > size) return ERANGE;
    char* p = buf;
    pw->pw_name = strcpy(p, name), p += strlen(name) + 1;
    pw->pw_passwd = strcpy(p, "x"), p += 2;
    pw->pw_gecos = strcpy(p, ""), p += 1;
    pw->pw_dir = strcpy(p, home), p += strlen(home) + 1;
    pw->pw_shell = strcpy(p, "/bin/ksh");
    pw->pw_uid = uid;
    pw->pw_gid = uid;
    return 0;
}

int getpwuid_r(uid_t uid, struct passwd* pw, char* buf, size_t size, struct passwd** result) {
    *result = NULL;
    char name[64];
    long n = user_name(uid, name, sizeof name - 1);
    if (n < 0 || n >= (long)sizeof name - 1) return 0;
    name[n] = 0;
    // Root is always there; any other unknown uid comes back as its
    // number: no such account.
    if (uid == 0 && name[0] >= '0' && name[0] <= '9') strcpy(name, "root");
    else if (user_id(name) != (long)uid || (name[0] >= '0' && name[0] <= '9')) return 0;
    int e = fill_passwd(uid, name, pw, buf, size);
    if (!e) *result = pw;
    return e;
}

int getpwnam_r(const char* name, struct passwd* pw, char* buf, size_t size, struct passwd** result) {
    *result = NULL;
    long uid = !strcmp(name, "root") ? 0 : user_id(name);
    if (uid < 0 || (name[0] >= '0' && name[0] <= '9')) return 0;
    int e = fill_passwd((uid_t)uid, name, pw, buf, size);
    if (!e) *result = pw;
    return e;
}

static struct passwd pw_entry;
static char pw_buf[256];

struct passwd* getpwuid(uid_t uid) {
    struct passwd* r;
    getpwuid_r(uid, &pw_entry, pw_buf, sizeof pw_buf, &r);
    return r;
}

struct passwd* getpwnam(const char* name) {
    struct passwd* r;
    getpwnam_r(name, &pw_entry, pw_buf, sizeof pw_buf, &r);
    return r;
}

static int pw_listed;

struct passwd* getpwent(void) {
    if (pw_listed) return NULL;
    pw_listed = 1;
    return getpwuid((uid_t)getuid());
}

void setpwent(void) {
    pw_listed = 0;
}

void endpwent(void) {
    pw_listed = 0;
}

static int fill_group(gid_t gid, struct group* gr, char* buf, size_t size, struct group** result) {
    struct passwd pw, *found;
    char tmp[256];
    *result = NULL;
    getpwuid_r(gid, &pw, tmp, sizeof tmp, &found);
    if (!found) return 0;
    size_t n = strlen(pw.pw_name) + 1;
    if (n + 2 + 2 * sizeof(char*) > size) return ERANGE;
    char** members = (char**)buf;
    char* p = buf + 2 * sizeof(char*);
    gr->gr_name = strcpy(p, pw.pw_name);
    gr->gr_passwd = strcpy(p + n, "x");
    members[0] = gr->gr_name;
    members[1] = NULL;
    gr->gr_mem = members;
    gr->gr_gid = gid;
    *result = gr;
    return 0;
}

int getgrgid_r(gid_t gid, struct group* gr, char* buf, size_t size, struct group** result) {
    return fill_group(gid, gr, buf, size, result);
}

int getgrnam_r(const char* name, struct group* gr, char* buf, size_t size, struct group** result) {
    long uid = user_id(name);
    *result = NULL;
    if (uid < 0) return 0;
    return fill_group((gid_t)uid, gr, buf, size, result);
}

static struct group gr_entry;
static char gr_buf[256] __attribute__((aligned(8)));

struct group* getgrgid(gid_t gid) {
    struct group* r;
    getgrgid_r(gid, &gr_entry, gr_buf, sizeof gr_buf, &r);
    return r;
}

struct group* getgrnam(const char* name) {
    struct group* r;
    getgrnam_r(name, &gr_entry, gr_buf, sizeof gr_buf, &r);
    return r;
}

char* nl_langinfo(nl_item item) {
    switch (item) {
        case CODESET: return "UTF-8";
        case RADIXCHAR: return ".";
        case D_T_FMT: return "%a %b %e %H:%M:%S %Y";
        case D_FMT: return "%m/%d/%y";
        case T_FMT: return "%H:%M:%S";
        default: return "";
    }
}

// ---- stack protector ---------------------------------------------------------
// What -fstack-protector code calls: the canary it checks each frame
// against, and what it does when a frame's canary was overwritten. The
// canary is fixed, not random, since KOS has no per-program random start.
unsigned long __stack_chk_guard = 0x2f8a1c55d39b0e47UL;

__attribute__((noreturn)) void __stack_chk_fail(void) {
    static const char msg[] = "stack smashing detected\n";
    write(2, msg, sizeof msg - 1);
    abort();
}

// ---- syslog.h -------------------------------------------------------------------
// No log daemon: messages go to stderr.

static const char* log_ident;
static int log_option;
static int log_mask = 0xff;

void openlog(const char* ident, int option, int facility) {
    (void)facility;
    log_ident = ident;
    log_option = option;
}

void vsyslog(int priority, const char* format, va_list args) {
    if (!(log_mask & LOG_MASK(LOG_PRI(priority)))) return;
    char line[1024];
    int n = 0;
    if (log_ident) n = snprintf(line, sizeof line, "%s", log_ident);
    if (log_option & LOG_PID) n += snprintf(line + n, sizeof line - n, "[%d]", (int)getpid());
    if (n) n += snprintf(line + n, sizeof line - n, ": ");
    if (n < (int)sizeof line) n += vsnprintf(line + n, sizeof line - n, format, args);
    if (n >= (int)sizeof line) n = sizeof line - 1;
    if (n == 0 || line[n - 1] != '\n') line[n++] = '\n';
    write(2, line, n);
}

void syslog(int priority, const char* format, ...) {
    va_list args;
    va_start(args, format);
    vsyslog(priority, format, args);
    va_end(args);
}

void closelog(void) {
    log_ident = NULL;
}

int setlogmask(int mask) {
    int old = log_mask;
    if (mask) log_mask = mask;
    return old;
}

// ---- sigsetjmp ------------------------------------------------------------------------

void __kos_sigsetjmp_save(sigjmp_buf env, int save) {
    env->__saved = save;
    if (save) {
        sigset_t now;
        sigprocmask(SIG_BLOCK, NULL, &now);
        env->__mask = now;
    }
}

void siglongjmp(sigjmp_buf env, int v) {
    if (env->__saved) {
        sigset_t mask = env->__mask;
        sigprocmask(SIG_SETMASK, &mask, NULL);
    }
    longjmp(env->__buf, v);
}
