#ifndef C_SYS_PRCTL_H
#define C_SYS_PRCTL_H

#include "../__kos_c.h"
__KOS_BEGIN_C

// Linux's prctl (linux.c): PR_SET_NAME / PR_GET_NAME name the calling
// thread (as pthread_setname_np does); other options fail with EINVAL.

#define PR_SET_PDEATHSIG 1
#define PR_SET_DUMPABLE 4
#define PR_SET_NAME 15
#define PR_GET_NAME 16
#define PR_GET_TIMERSLACK 30
#define PR_SET_TIMERSLACK 29
#define PR_SET_THP_DISABLE 41
#define PR_SVE_SET_VL 50
#define PR_SVE_GET_VL 51

int prctl(int option, ...) __KOS_NOTHROW;

__KOS_END_C
#endif // C_SYS_PRCTL_H
