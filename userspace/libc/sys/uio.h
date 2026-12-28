#ifndef C_SYS_UIO_H
#define C_SYS_UIO_H

#include "../__kos_c.h"
__KOS_BEGIN_C

// Reading and writing several buffers at once (posix.c).

__KOS_END_C
#include "sys/types.h"
__KOS_BEGIN_C

#define IOV_MAX 1024

struct iovec {
    void* iov_base;
    size_t iov_len;
};

// read and write over each buffer in turn; a short read or write stops
// there. Returns the total, or -1.
ssize_t readv(int fd, const struct iovec* iov, int n) __KOS_NOTHROW;
ssize_t writev(int fd, const struct iovec* iov, int n) __KOS_NOTHROW;

__KOS_END_C
#endif //C_SYS_UIO_H
