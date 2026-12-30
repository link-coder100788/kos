#ifndef C_SIGNAL_H
#define C_SIGNAL_H

#include "__kos_c.h"
__KOS_BEGIN_C

// Signals (posix.c). The kernel delivers them: a program's handler runs
// the next time it would go back to running its own code, on its stack.
// They come from kill() and raise(), Ctrl+C (SIGINT, if the foreground
// program handles it; otherwise Ctrl+C ends it), and a child program
// ending (SIGCHLD, to the program that started it). Without a handler, a
// signal ends the program with status 128 + its number, unless its default
// is to be ignored (SIGCHLD, SIGCONT, SIGURG, SIGWINCH).
//
// A handled signal makes sleep, nanosleep, poll, select, pause and waitpid
// stop early with EINTR; other calls finish first (as with SA_RESTART).
// Only one of each signal is ever pending. Timers (alarm, setitimer,
// timer_create) send SIGALRM or their own signal. There's no stopping
// (SIGSTOP ends the program like SIGKILL), and a write to a closed pipe
// fails with EPIPE without sending SIGPIPE.
//
// Faults are signals: a bad address or one mprotect forbids (SIGSEGV), a
// misaligned access (SIGBUS), an undefined instruction (SIGILL) or brk
// (SIGTRAP) runs the faulting thread's handler at once, with si_addr and
// si_code (SEGV_MAPERR, SEGV_ACCERR...) saying what happened, and the
// registers in the ucontext_t (ucontext.h) its SA_SIGINFO handler gets as
// its third argument. The handler can change them (uc_mcontext.pc, say)
// and return to carry on from there, or fix what was wrong (mprotect) and
// return to run the instruction again. Without a handler, or if the
// thread blocks the signal, the program ends with 128 + its number (139
// for SIGSEGV). A handler with SA_ONSTACK runs on the thread's alternate
// stack (sigaltstack), so it can handle the stack itself overflowing.

__KOS_END_C
#include "sys/types.h"
__KOS_BEGIN_C

typedef int sig_atomic_t;
typedef void (*sighandler_t)(int);
typedef unsigned long sigset_t;

#define SIG_DFL ((sighandler_t)0)
#define SIG_IGN ((sighandler_t)1)
#define SIG_ERR ((sighandler_t)-1)

// Linux's numbers.
#define SIGHUP 1
#define SIGINT 2
#define SIGQUIT 3
#define SIGILL 4
#define SIGTRAP 5
#define SIGABRT 6
#define SIGIOT SIGABRT
#define SIGBUS 7
#define SIGFPE 8
#define SIGKILL 9
#define SIGUSR1 10
#define SIGSEGV 11
#define SIGUSR2 12
#define SIGPIPE 13
#define SIGALRM 14
#define SIGTERM 15
#define SIGSTKFLT 16
#define SIGCHLD 17
#define SIGCONT 18
#define SIGSTOP 19
#define SIGTSTP 20
#define SIGTTIN 21
#define SIGTTOU 22
#define SIGURG 23
#define SIGXCPU 24
#define SIGXFSZ 25
#define SIGVTALRM 26
#define SIGPROF 27
#define SIGWINCH 28
#define SIGIO 29
#define SIGPOLL SIGIO
#define SIGPWR 30
#define SIGSYS 31
#define NSIG 32
// Real-time signals: KOS has 31 signals in all, so just one, 31 (Linux's
// SIGSYS, which KOS never sends).
#define SIGRTMIN 31
#define SIGRTMAX 31
#define _NSIG NSIG

// sa_flags. SA_RESTART is always so; SA_NOCLDSTOP changes nothing.
#define SA_NOCLDSTOP 1
#define SA_NOCLDWAIT 2
#define SA_SIGINFO 4
#define SA_ONSTACK 0x08000000
#define SA_RESTART 0x10000000
#define SA_NODEFER 0x40000000
#define SA_RESETHAND 0x80000000

// sigprocmask's how.
#define SIG_BLOCK 0
#define SIG_UNBLOCK 1
#define SIG_SETMASK 2

// si_code.
#define SI_USER 0
#define SI_KERNEL 0x80
// SIGSEGV's: nothing mapped there; there, but not allowed.
#define SEGV_MAPERR 1
#define SEGV_ACCERR 2
// SIGBUS's: misaligned; something else.
#define BUS_ADRALN 1
#define BUS_ADRERR 2
#define BUS_OBJERR 3
// SIGILL's, SIGTRAP's, SIGFPE's.
#define ILL_ILLOPC 1
#define ILL_ILLOPN 2
#define ILL_ILLADR 3
#define ILL_ILLTRP 4
#define ILL_PRVOPC 5
#define ILL_PRVREG 6
#define ILL_COPROC 7
#define ILL_BADSTK 8
#define TRAP_BRKPT 1
#define TRAP_TRACE 2
#define FPE_INTDIV 1
#define FPE_INTOVF 2
#define FPE_FLTDIV 3
#define FPE_FLTOVF 4
#define FPE_FLTUND 5
#define FPE_FLTRES 6
#define FPE_FLTINV 7
#define FPE_FLTSUB 8
// Who sent it: sigqueue, a timer, a message queue, asynchronous I/O.
#define SI_QUEUE -1
#define SI_TIMER -2
#define SI_MESGQ -3
#define SI_ASYNCIO -4
// SIGPOLL's.
#define POLL_IN 1
#define POLL_OUT 2
#define POLL_MSG 3
#define POLL_ERR 4
#define POLL_PRI 5
#define POLL_HUP 6
// SIGCHLD's.
#define CLD_EXITED 1
#define CLD_KILLED 2
#define CLD_DUMPED 3
#define CLD_TRAPPED 4
#define CLD_STOPPED 5
#define CLD_CONTINUED 6

// An alternate signal stack (sigaltstack).
typedef struct {
    void* ss_sp;
    int ss_flags;
    size_t ss_size;
} stack_t;
#define SS_ONSTACK 1
#define SS_DISABLE 2
#define MINSIGSTKSZ 2048
#define SIGSTKSZ 16384

union sigval {
    int sival_int;
    void* sival_ptr;
};

typedef struct {
    int si_signo;
    int si_errno;
    int si_code;
    pid_t si_pid;    // (0: KOS doesn't say who sent it)
    uid_t si_uid;
    int si_status;
    void* si_addr;
    union sigval si_value;
} siginfo_t;
// SIGPOLL's band (KOS never sends SIGPOLL).
#define si_band si_status

// For timer_create.
#define SIGEV_SIGNAL 0
#define SIGEV_NONE 1
#define SIGEV_THREAD 2
struct sigevent {
    union sigval sigev_value;
    int sigev_signo;
    int sigev_notify;
    void (*sigev_notify_function)(union sigval);
    void* sigev_notify_attributes;
};

struct sigaction {
    union {
        sighandler_t sa_handler;
        void (*sa_sigaction)(int, siginfo_t*, void*);
    };
    sigset_t sa_mask;   // also blocked while the handler runs
    int sa_flags;
    void (*sa_restorer)(void);
};

// Sets what signal `sig` does: a function to call, SIG_DFL or SIG_IGN
// (it stays set after the handler runs). Returns what it did before, or
// SIG_ERR with errno EINVAL (a bad number, or SIGKILL and SIGSTOP).
sighandler_t signal(int sig, sighandler_t handler) __KOS_NOTHROW;
// Sets (if act isn't NULL) and gets (if old isn't NULL) sig's action.
// While the handler runs, sig itself (unless SA_NODEFER) and sa_mask are
// blocked. 0, or -1 with EINVAL.
int sigaction(int sig, const struct sigaction* act, struct sigaction* old) __KOS_NOTHROW;
// Sends sig to this program: a handler runs before raise returns.
int raise(int sig) __KOS_NOTHROW;
// Sends sig to program pid (0 for itself; only root may signal another
// user's programs). sig 0 only checks pid is there. 0, or -1 with errno
// ESRCH, EPERM or EINVAL.
int kill(pid_t pid, int sig) __KOS_NOTHROW;
// Sends sig to every program in process group pgrp: kill(-pgrp, sig).
int killpg(pid_t pgrp, int sig) __KOS_NOTHROW;

// Blocks (SIG_BLOCK), unblocks (SIG_UNBLOCK) or sets (SIG_SETMASK) the
// signals in *set (if not NULL), putting the mask before in *old (if not
// NULL). A blocked signal stays pending until unblocked. SIGKILL and
// SIGSTOP can't be blocked.
int sigprocmask(int how, const sigset_t* set, sigset_t* old) __KOS_NOTHROW;
// The same, for the calling thread (each thread has its own mask);
// returns an error number.
int pthread_sigmask(int how, const sigset_t* set, sigset_t* old) __KOS_NOTHROW;
// The signals that are pending (blocked ones).
int sigpending(sigset_t* set) __KOS_NOTHROW;
// Waits for a signal with *mask as the blocked mask, then runs its handler
// and returns -1 with EINTR (and the old mask back).
int sigsuspend(const sigset_t* mask) __KOS_NOTHROW;
// Waits until one of the signals in *set is pending, takes it without
// running its handler, and puts it in *sig. Returns 0, or an error number
// (EINTR if a signal outside *set that isn't blocked came first). Block
// the signals in *set first, as POSIX asks; they're held for sigwait even
// if the program has no handler for them.
int sigwait(const sigset_t* set, int* sig) __KOS_NOTHROW;

int sigemptyset(sigset_t* set) __KOS_NOTHROW;
int sigfillset(sigset_t* set) __KOS_NOTHROW;
int sigaddset(sigset_t* set, int sig) __KOS_NOTHROW;
int sigdelset(sigset_t* set, int sig) __KOS_NOTHROW;
int sigismember(const sigset_t* set, int sig) __KOS_NOTHROW;

// Sets (if ss isn't NULL) the calling thread's alternate signal stack,
// where handlers set up with SA_ONSTACK run, and gets the old one (if old
// isn't NULL: SS_ONSTACK in its flags if the thread is on it now, and
// SS_DISABLE if there's none). ss_flags SS_DISABLE removes it. 0, or -1
// with EPERM (it's on it), ENOMEM (smaller than MINSIGSTKSZ) or EFAULT.
int sigaltstack(const stack_t* ss, stack_t* old) __KOS_NOTHROW;

// The signal's name ("Interrupt"...).
char* strsignal(int sig) __KOS_NOTHROW;
void psignal(int sig, const char* prefix) __KOS_NOTHROW;

__KOS_END_C
#endif //C_SIGNAL_H
