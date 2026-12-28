#ifndef C_SYS_EVENTFD_H
#define C_SYS_EVENTFD_H

#include "../__kos_c.h"
__KOS_BEGIN_C

// Linux's eventfd (linux.c). KOS doesn't have it yet: ENOSYS. Use a pipe.

#define EFD_SEMAPHORE 1
#define EFD_CLOEXEC 02000000
#define EFD_NONBLOCK 04000
typedef unsigned long long eventfd_t;

int eventfd(unsigned int initval, int flags) __KOS_NOTHROW;

__KOS_END_C
#endif // C_SYS_EVENTFD_H
