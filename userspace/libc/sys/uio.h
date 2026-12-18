#ifndef C_SYS_UIO_H
#define C_SYS_UIO_H

// Reading and writing several buffers at once (posix.c).

#include "sys/types.h"

#define IOV_MAX 1024

struct iovec {
    void* iov_base;
    size_t iov_len;
};

// read and write over each buffer in turn; a short read or write stops
// there. Returns the total, or -1.
ssize_t readv(int fd, const struct iovec* iov, int n);
ssize_t writev(int fd, const struct iovec* iov, int n);

#endif //C_SYS_UIO_H
