#ifndef KOS_V_POLL_H
#define KOS_V_POLL_H

// poll() for V's os module. KOS can't wait on descriptors yet, so every
// descriptor is reported ready for what was asked (a read then blocks
// until there's data, as without poll).

#define POLLIN 0x001
#define POLLPRI 0x002
#define POLLOUT 0x004
#define POLLERR 0x008
#define POLLHUP 0x010
#define POLLNVAL 0x020

typedef unsigned long nfds_t;

struct pollfd {
    int fd;
    short events;
    short revents;
};

int poll(struct pollfd* fds, nfds_t n, int timeout_ms);

#endif
