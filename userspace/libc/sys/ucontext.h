#ifndef C_SYS_UCONTEXT_H
#define C_SYS_UCONTEXT_H

#include "../__kos_c.h"
__KOS_BEGIN_C

// The registers a signal interrupted (signal.h): a handler set up with
// SA_SIGINFO gets a ucontext_t* as its third argument. The fields are
// named as on Linux (uc_mcontext.pc, .sp, .regs[], .fault_address), and
// the program carries on from them, as the handler leaves them, when it
// returns. The kernel lays it out (process::UContext): don't change it.

__KOS_END_C
#include <stddef.h>
#include "../signal.h"
__KOS_BEGIN_C

typedef struct {
    unsigned long long fault_address;  // the address that faulted (FAR), or 0
    unsigned long long regs[31];       // x0-x30
    unsigned long long sp;
    unsigned long long pc;
    unsigned long long pstate;         // only its condition flags (NZCV) come back
    unsigned long long fpsr;
    unsigned long long fpcr;
    unsigned long long __pad;
#ifdef __TINYC__
    struct { unsigned long long lo, hi; } vregs[32];  // tcc has no 128-bit integers
#else
    __uint128_t vregs[32];             // v0-v31
#endif
} mcontext_t;

typedef struct ucontext_t {
    unsigned long uc_flags;
    struct ucontext_t* uc_link;
    stack_t uc_stack;
    sigset_t uc_sigmask;               // what was blocked before the handler; restored after it
    unsigned long __pad;
    mcontext_t uc_mcontext;
} ucontext_t;

#ifndef __TINYC__
_Static_assert(offsetof(ucontext_t, uc_mcontext) == 64, "ucontext_t must match the kernel's");
_Static_assert(offsetof(mcontext_t, vregs) == 304, "mcontext_t must match the kernel's");
#endif

__KOS_END_C
#endif // C_SYS_UCONTEXT_H
