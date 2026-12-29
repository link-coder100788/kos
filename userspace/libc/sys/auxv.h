#ifndef C_SYS_AUXV_H
#define C_SYS_AUXV_H

#include "../__kos_c.h"
__KOS_BEGIN_C

// getauxval (linux.c): what Linux passes a program in its auxiliary
// vector. KOS has AT_HWCAP and AT_HWCAP2 (what the CPU can do: asm/hwcap.h,
// from the kernel), AT_PAGESZ, and AT_SECURE (always 0); anything else is
// 0 with errno ENOENT.
#define AT_NULL 0
#define AT_PAGESZ 6
#define AT_PLATFORM 15
#define AT_HWCAP 16
#define AT_CLKTCK 17
#define AT_SECURE 23
#define AT_RANDOM 25
#define AT_HWCAP2 26
#define AT_EXECFN 31
#define AT_MINSIGSTKSZ 51

unsigned long getauxval(unsigned long type) __KOS_NOTHROW;

__KOS_END_C
#endif // C_SYS_AUXV_H
