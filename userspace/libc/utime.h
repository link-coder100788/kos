#ifndef C_UTIME_H
#define C_UTIME_H

// Setting a file's access and modification times (file.c).

#include "sys/types.h"
#include "time.h"

struct utimbuf {
    time_t actime;    // access time
    time_t modtime;   // modification time
};

// KOS's files keep their own times, which programs can't set: utime
// fails with ENOENT if path doesn't exist, and ENOTSUP if it does.
int utime(const char* path, const struct utimbuf* times);

#endif //C_UTIME_H
