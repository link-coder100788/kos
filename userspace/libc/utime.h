#ifndef C_UTIME_H
#define C_UTIME_H

#include "__kos_c.h"
__KOS_BEGIN_C

// Setting a file's access and modification times (file.c).

__KOS_END_C
#include "sys/types.h"
__KOS_BEGIN_C
__KOS_END_C
#include "time.h"
__KOS_BEGIN_C

struct utimbuf {
    time_t actime;    // access time
    time_t modtime;   // modification time
};

// KOS's files keep their own times, which programs can't set: utime
// fails with ENOENT if path doesn't exist, and ENOTSUP if it does.
int utime(const char* path, const struct utimbuf* times) __KOS_NOTHROW;

__KOS_END_C
#endif //C_UTIME_H
