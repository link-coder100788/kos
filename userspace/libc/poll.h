#ifndef C_POLL_H
#define C_POLL_H

#include "__kos_c.h"
__KOS_BEGIN_C

// Waiting for descriptors to be ready (posix.c): pipes, sockets, files
// (always ready), and the console (always ready: reading it waits for a
// line).

#define POLLIN 0x001
#define POLLPRI 0x002
#define POLLOUT 0x004
#define POLLERR 0x008
#define POLLHUP 0x010
#define POLLNVAL 0x020
#define POLLRDNORM POLLIN
#define POLLWRNORM POLLOUT
#define POLLRDBAND 0x080
#define POLLWRBAND 0x200

typedef unsigned long nfds_t;

struct pollfd {
    int fd;          // the descriptor (negative: skipped)
    short events;    // what to wait for
    short revents;   // what happened: events that hold, or POLLERR, POLLHUP, POLLNVAL
};

// Waits until one of fds is ready for what it asks (or timeout ms pass; -1
// waits for ever, 0 doesn't wait), fills in revents, and returns how many
// are ready (0 on timeout). -1 with errno EINTR if a handled signal came,
// EINVAL for more than 1024.
int poll(struct pollfd* fds, nfds_t n, int timeout) __KOS_NOTHROW;

__KOS_END_C
#endif //C_POLL_H
