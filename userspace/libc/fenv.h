#ifndef C_FENV_H
#define C_FENV_H

#include "__kos_c.h"
__KOS_BEGIN_C

// The floating-point environment (fenv.c): AArch64's rounding mode (FPCR)
// and exception flags (FPSR). Exceptions only set flags; none trap.

typedef struct {
    unsigned int __fpcr;
    unsigned int __fpsr;
} fenv_t;
typedef unsigned int fexcept_t;

#define FE_INVALID 1
#define FE_DIVBYZERO 2
#define FE_OVERFLOW 4
#define FE_UNDERFLOW 8
#define FE_INEXACT 16
#define FE_ALL_EXCEPT 31

#define FE_TONEAREST 0
#define FE_UPWARD 0x400000
#define FE_DOWNWARD 0x800000
#define FE_TOWARDZERO 0xc00000

#define FE_DFL_ENV ((const fenv_t*)-1)

int feclearexcept(int excepts) __KOS_NOTHROW;
int fetestexcept(int excepts) __KOS_NOTHROW;
int feraiseexcept(int excepts) __KOS_NOTHROW;
int fegetexceptflag(fexcept_t* flags, int excepts) __KOS_NOTHROW;
int fesetexceptflag(const fexcept_t* flags, int excepts) __KOS_NOTHROW;
int fegetround(void) __KOS_NOTHROW;
int fesetround(int mode) __KOS_NOTHROW;
int fegetenv(fenv_t* env) __KOS_NOTHROW;
int fesetenv(const fenv_t* env) __KOS_NOTHROW;
int feholdexcept(fenv_t* env) __KOS_NOTHROW;
int feupdateenv(const fenv_t* env) __KOS_NOTHROW;

__KOS_END_C
#endif // C_FENV_H
