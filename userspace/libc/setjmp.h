#ifndef C_SETJMP_H
#define C_SETJMP_H

#include "__kos_c.h"
__KOS_BEGIN_C

// setjmp(j) returns 0, and longjmp(j, v) later returns from that setjmp a
// second time, with v (1 if v is 0). The function that called setjmp must
// not have returned yet. See setjmp.s.

// x19-x30, sp and d8-d15: what a function must keep for its caller.
typedef unsigned long jmp_buf[21];

// Saves where this call is into j. Returns 0 now, and longjmp's v when
// longjmp(j, v) comes back here. Local variables changed since setjmp
// that aren't volatile may have either value after the return.
int setjmp(jmp_buf j) __KOS_NOTHROW;
// Goes back to where setjmp(j) was called, making it return v (1 if v is
// 0). Never returns.
__attribute__((noreturn)) void longjmp(jmp_buf j, int v) __KOS_NOTHROW;
// _setjmp and _longjmp are the same (setjmp never saves the signal mask).
#define _setjmp setjmp
#define _longjmp longjmp

// setjmp that also saves the blocked signals if `save` isn't 0, which
// siglongjmp then puts back (so jumping out of a signal handler unblocks
// its signal). posix.c.
typedef struct {
    jmp_buf __buf;
    int __saved;
    unsigned long __mask;
} sigjmp_buf[1];
void __kos_sigsetjmp_save(sigjmp_buf env, int save) __KOS_NOTHROW;
#define sigsetjmp(env, save) (__kos_sigsetjmp_save((env), (save)), setjmp((env)->__buf))
__attribute__((noreturn)) void siglongjmp(sigjmp_buf env, int v) __KOS_NOTHROW;

__KOS_END_C
#endif //C_SETJMP_H
