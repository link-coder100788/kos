#ifndef C_SYS_SELECT_H
#define C_SYS_SELECT_H

#include "../__kos_c.h"
__KOS_BEGIN_C

// select (posix.c), done with poll.

__KOS_END_C
#include "sys/types.h"
__KOS_BEGIN_C
__KOS_END_C
#include "sys/time.h"
__KOS_BEGIN_C
__KOS_END_C
#include "signal.h"
__KOS_BEGIN_C

#define FD_SETSIZE 1024

typedef struct {
    unsigned long bits[FD_SETSIZE / (8 * sizeof(unsigned long))];
} fd_set;

#define FD_ZERO(s) do { for (unsigned long _i = 0; _i < sizeof((s)->bits) / sizeof((s)->bits[0]); _i++) (s)->bits[_i] = 0; } while (0)
#define FD_SET(fd, s) ((s)->bits[(fd) / (8 * sizeof(unsigned long))] |= 1UL << ((fd) % (8 * sizeof(unsigned long))))
#define FD_CLR(fd, s) ((s)->bits[(fd) / (8 * sizeof(unsigned long))] &= ~(1UL << ((fd) % (8 * sizeof(unsigned long)))))
#define FD_ISSET(fd, s) (((s)->bits[(fd) / (8 * sizeof(unsigned long))] >> ((fd) % (8 * sizeof(unsigned long)))) & 1)

// Waits until one of the descriptors below n in the sets is ready to read,
// write or has an error (or the timeout passes; NULL waits for ever),
// leaves only those in the sets, and returns how many there are. -1 with
// errno EINTR, EBADF or EINVAL.
int select(int n, fd_set* read, fd_set* write, fd_set* except, struct timeval* timeout) __KOS_NOTHROW;
// select with a timespec, and sigmask blocked while it waits.
int pselect(int n, fd_set* read, fd_set* write, fd_set* except, const struct timespec* timeout, const sigset_t* sigmask) __KOS_NOTHROW;

__KOS_END_C
#endif //C_SYS_SELECT_H
