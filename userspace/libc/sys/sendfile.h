#ifndef C_SYS_SENDFILE_H
#define C_SYS_SENDFILE_H

#include "../__kos_c.h"
__KOS_BEGIN_C

// Copies count bytes from in (at *offset, which moves on, if offset isn't
// NULL; else from in's position) to out (linux.c: by reading and writing).
// Returns how many it copied, or -1.

__KOS_END_C
#include "types.h"
__KOS_BEGIN_C

ssize_t sendfile(int out, int in, off_t* offset, size_t count) __KOS_NOTHROW;

__KOS_END_C
#endif // C_SYS_SENDFILE_H
