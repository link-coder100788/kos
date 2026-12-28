#ifndef C_SYS_FILE_H
#define C_SYS_FILE_H

// flock (linux.c). KOS has no file locks yet: flock always succeeds, so it
// keeps nothing out (fine for one program at a time).

#include "../__kos_c.h"
__KOS_BEGIN_C

#define LOCK_SH 1
#define LOCK_EX 2
#define LOCK_NB 4
#define LOCK_UN 8

int flock(int fd, int op) __KOS_NOTHROW;

__KOS_END_C
#endif // C_SYS_FILE_H
