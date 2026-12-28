// fenv.h: AArch64's FPCR (rounding mode, bits 22-23) and FPSR (sticky
// exception flags, bits 0-4). tcc can't read them (no inline assembly):
// there they're always round-to-nearest with no flags.

#include "fenv.h"

#ifdef __TINYC__
static unsigned int get_fpcr(void) { return 0; }
static void set_fpcr(unsigned int v) { (void)v; }
static unsigned int get_fpsr(void) { return 0; }
static void set_fpsr(unsigned int v) { (void)v; }
#else
static unsigned int get_fpcr(void) {
    unsigned long v;
    __asm__ volatile("mrs %0, fpcr" : "=r"(v));
    return (unsigned int)v;
}
static void set_fpcr(unsigned int v) {
    __asm__ volatile("msr fpcr, %0" ::"r"((unsigned long)v));
}
static unsigned int get_fpsr(void) {
    unsigned long v;
    __asm__ volatile("mrs %0, fpsr" : "=r"(v));
    return (unsigned int)v;
}
static void set_fpsr(unsigned int v) {
    __asm__ volatile("msr fpsr, %0" ::"r"((unsigned long)v));
}
#endif

int feclearexcept(int excepts) {
    set_fpsr(get_fpsr() & ~(unsigned int)(excepts & FE_ALL_EXCEPT));
    return 0;
}

int fetestexcept(int excepts) {
    return (int)(get_fpsr() & (unsigned int)(excepts & FE_ALL_EXCEPT));
}

int feraiseexcept(int excepts) {
    set_fpsr(get_fpsr() | (unsigned int)(excepts & FE_ALL_EXCEPT));
    return 0;
}

int fegetexceptflag(fexcept_t* flags, int excepts) {
    *flags = get_fpsr() & (unsigned int)(excepts & FE_ALL_EXCEPT);
    return 0;
}

int fesetexceptflag(const fexcept_t* flags, int excepts) {
    unsigned int mask = (unsigned int)(excepts & FE_ALL_EXCEPT);
    set_fpsr((get_fpsr() & ~mask) | (*flags & mask));
    return 0;
}

int fegetround(void) {
    return (int)(get_fpcr() & 0xc00000);
}

int fesetround(int mode) {
    if (mode & ~0xc00000) return -1;
    set_fpcr((get_fpcr() & ~0xc00000u) | (unsigned int)mode);
    return 0;
}

int fegetenv(fenv_t* env) {
    env->__fpcr = get_fpcr();
    env->__fpsr = get_fpsr();
    return 0;
}

int fesetenv(const fenv_t* env) {
    if (env == FE_DFL_ENV) {
        set_fpcr(0);
        set_fpsr(0);
    } else {
        set_fpcr(env->__fpcr);
        set_fpsr(env->__fpsr);
    }
    return 0;
}

int feholdexcept(fenv_t* env) {
    fegetenv(env);
    set_fpsr(0);
    return 0;
}

int feupdateenv(const fenv_t* env) {
    unsigned int raised = get_fpsr() & FE_ALL_EXCEPT;
    fesetenv(env);
    feraiseexcept((int)raised);
    return 0;
}
