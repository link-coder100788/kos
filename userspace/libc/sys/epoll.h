#ifndef C_SYS_EPOLL_H
#define C_SYS_EPOLL_H

#include "../__kos_c.h"
__KOS_BEGIN_C

// Linux's epoll (linux.c). KOS doesn't have it yet: epoll_create fails
// with ENOSYS. Use poll (poll.h).

__KOS_END_C
#include <stdint.h>
__KOS_BEGIN_C

#define EPOLLIN 0x001
#define EPOLLPRI 0x002
#define EPOLLOUT 0x004
#define EPOLLERR 0x008
#define EPOLLHUP 0x010
#define EPOLLRDHUP 0x2000
#define EPOLLONESHOT (1u << 30)
#define EPOLLET (1u << 31)
#define EPOLL_CTL_ADD 1
#define EPOLL_CTL_DEL 2
#define EPOLL_CTL_MOD 3
#define EPOLL_CLOEXEC 02000000

typedef union epoll_data {
    void* ptr;
    int fd;
    uint32_t u32;
    uint64_t u64;
} epoll_data_t;

struct epoll_event {
    uint32_t events;
    epoll_data_t data;
};

int epoll_create(int size) __KOS_NOTHROW;
int epoll_create1(int flags) __KOS_NOTHROW;
int epoll_ctl(int epfd, int op, int fd, struct epoll_event* event) __KOS_NOTHROW;
int epoll_wait(int epfd, struct epoll_event* events, int max, int timeout) __KOS_NOTHROW;

__KOS_END_C
#endif // C_SYS_EPOLL_H
