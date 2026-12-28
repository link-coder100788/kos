#ifndef C_SYS_SOCKET_H
#define C_SYS_SOCKET_H

#include "../__kos_c.h"
__KOS_BEGIN_C

// BSD sockets (socket.c): TCP and UDP over IPv4, as file descriptors, so
// read, write, close, poll and fcntl's O_NONBLOCK work on them too. A
// socket binds to a port on this machine (the address is ignored), and
// connect waits until it's connected (or failed) even on a non-blocking
// socket. No IPv6, Unix-domain or raw sockets, and socket options are
// accepted but do nothing.

__KOS_END_C
#include "sys/types.h"
__KOS_BEGIN_C
__KOS_END_C
#include "sys/uio.h"
__KOS_BEGIN_C

typedef unsigned int socklen_t;
typedef unsigned short sa_family_t;

#define AF_UNSPEC 0
#define AF_UNIX 1
#define AF_LOCAL AF_UNIX
#define AF_INET 2
#define AF_INET6 10
#define PF_UNSPEC AF_UNSPEC
#define PF_UNIX AF_UNIX
#define PF_INET AF_INET
#define PF_INET6 AF_INET6

#define SOCK_STREAM 1
#define SOCK_DGRAM 2
#define SOCK_RAW 3
#define SOCK_SEQPACKET 5
#define SOCK_NONBLOCK 04000
#define SOCK_CLOEXEC 02000000

#define SOL_SOCKET 1
#define SO_DEBUG 1
#define SO_REUSEADDR 2
#define SO_TYPE 3
#define SO_ERROR 4
#define SO_DONTROUTE 5
#define SO_BROADCAST 6
#define SO_SNDBUF 7
#define SO_RCVBUF 8
#define SO_KEEPALIVE 9
#define SO_OOBINLINE 10
// A Unix socket's peer (Linux's): getsockopt fails with ENOPROTOOPT on KOS,
// whose Unix sockets come only from socketpair.
#define SO_PEERCRED 17
#define SOL_RAW 255
// Linux's raw packets (KOS has none: socket() fails).
#ifndef AF_PACKET
#define AF_PACKET 17
#endif
struct ucred {
    pid_t pid;
    uid_t uid;
    gid_t gid;
};
#define SO_LINGER 13
#define SO_REUSEPORT 15
#define SO_RCVLOWAT 18
#define SO_SNDLOWAT 19
#define SO_RCVTIMEO 20
#define SO_SNDTIMEO 21
#define SO_ACCEPTCONN 30
#define SO_PRIORITY 12

#define SOMAXCONN 16

#define MSG_OOB 0x1
#define MSG_PEEK 0x2
#define MSG_DONTROUTE 0x4
#define MSG_CTRUNC 0x8
#define MSG_TRUNC 0x20
#define MSG_DONTWAIT 0x40
#define MSG_EOR 0x80
#define MSG_WAITALL 0x100
#define MSG_NOSIGNAL 0x4000
#define MSG_CMSG_CLOEXEC 0x40000000 // recvmsg: the descriptors it gets are close-on-exec

#define SHUT_RD 0
#define SHUT_WR 1
#define SHUT_RDWR 2

struct sockaddr {
    sa_family_t sa_family;
    char sa_data[14];
};

struct sockaddr_storage {
    sa_family_t ss_family;
    char __ss_padding[118];
    unsigned long __ss_align;
};

struct linger {
    int l_onoff;
    int l_linger;
};

struct msghdr {
    void* msg_name;
    socklen_t msg_namelen;
    struct iovec* msg_iov;
    size_t msg_iovlen;
    void* msg_control;
    size_t msg_controllen;
    int msg_flags;
};

struct cmsghdr {
    size_t cmsg_len;
    int cmsg_level;
    int cmsg_type;
};
// Control messages: the one KOS has is SCM_RIGHTS (level SOL_SOCKET),
// passing descriptors over a Unix-domain socket from socketpair. sendmsg
// sends those in its control data with the bytes; recvmsg gives the
// receiver new descriptors for them, in one SCM_RIGHTS message (and
// MSG_CTRUNC if they didn't all fit). Other control messages: sendmsg
// fails with EOPNOTSUPP.
#define SCM_RIGHTS 1
#define CMSG_ALIGN(n) (((n) + sizeof(size_t) - 1) & ~(sizeof(size_t) - 1))
#define CMSG_SPACE(n) (CMSG_ALIGN(n) + CMSG_ALIGN(sizeof(struct cmsghdr)))
#define CMSG_LEN(n) (CMSG_ALIGN(sizeof(struct cmsghdr)) + (n))
#define CMSG_DATA(c) ((unsigned char*)(c) + CMSG_ALIGN(sizeof(struct cmsghdr)))
#define CMSG_FIRSTHDR(m) ((m)->msg_controllen >= sizeof(struct cmsghdr) ? (struct cmsghdr*)(m)->msg_control : (struct cmsghdr*)0)
#define CMSG_NXTHDR(m, c) \
    ((unsigned char*)(c) + CMSG_ALIGN((c)->cmsg_len) + sizeof(struct cmsghdr) > (unsigned char*)(m)->msg_control + (m)->msg_controllen \
        ? (struct cmsghdr*)0 : (struct cmsghdr*)((unsigned char*)(c) + CMSG_ALIGN((c)->cmsg_len)))

// A new socket: AF_INET with SOCK_STREAM (TCP) or SOCK_DGRAM (UDP), maybe
// | SOCK_NONBLOCK. Returns its descriptor, or -1 (EAFNOSUPPORT,
// EPROTONOSUPPORT, EMFILE).
int socket(int domain, int type, int protocol) __KOS_NOTHROW;
// Gives it a local port (sockaddr_in's sin_port; 0 picks one). A UDP
// socket opens straight away.
int bind(int fd, const struct sockaddr* addr, socklen_t len) __KOS_NOTHROW;
// Starts accepting TCP connections (backlog is ignored).
int listen(int fd, int backlog) __KOS_NOTHROW;
// The next connection that has come in, as a new descriptor, with who it's
// from in *addr. A non-blocking listener gives EAGAIN when there's none.
int accept(int fd, struct sockaddr* addr, socklen_t* len) __KOS_NOTHROW;
int accept4(int fd, struct sockaddr* addr, socklen_t* len, int flags) __KOS_NOTHROW;
// TCP: connects, and waits until it has (ECONNREFUSED, ETIMEDOUT...).
// UDP: sets where send and write go.
int connect(int fd, const struct sockaddr* addr, socklen_t len) __KOS_NOTHROW;
ssize_t send(int fd, const void* buf, size_t n, int flags) __KOS_NOTHROW;
ssize_t recv(int fd, void* buf, size_t n, int flags) __KOS_NOTHROW;
ssize_t sendto(int fd, const void* buf, size_t n, int flags, const struct sockaddr* to, socklen_t len) __KOS_NOTHROW;
ssize_t recvfrom(int fd, void* buf, size_t n, int flags, struct sockaddr* from, socklen_t* len) __KOS_NOTHROW;
ssize_t sendmsg(int fd, const struct msghdr* msg, int flags) __KOS_NOTHROW;
ssize_t recvmsg(int fd, struct msghdr* msg, int flags) __KOS_NOTHROW;
// Our address and port, and the other end's.
int getsockname(int fd, struct sockaddr* addr, socklen_t* len) __KOS_NOTHROW;
int getpeername(int fd, struct sockaddr* addr, socklen_t* len) __KOS_NOTHROW;
// SHUT_WR or SHUT_RDWR ends a connection's sending; SHUT_RD does nothing.
int shutdown(int fd, int how) __KOS_NOTHROW;
// Options are accepted and ignored, except joining a multicast group
// (IP_ADD_MEMBERSHIP, IPV6_JOIN_GROUP), which fails with ENOPROTOOPT: KOS
// has no multicast. getsockopt gives SO_TYPE, SO_ERROR (0),
// SO_ACCEPTCONN and buffer sizes, and 0 for the rest.
int setsockopt(int fd, int level, int name, const void* value, socklen_t len) __KOS_NOTHROW;
int getsockopt(int fd, int level, int name, void* value, socklen_t* len) __KOS_NOTHROW;
// Two connected Unix-domain stream sockets (AF_UNIX, SOCK_STREAM, maybe
// | SOCK_NONBLOCK | SOCK_CLOEXEC): what's written to one is read from the
// other, both ways, and sendmsg can pass descriptors over them. Named
// Unix sockets (bind to a path) aren't on KOS: socket(AF_UNIX) fails.
int socketpair(int domain, int type, int protocol, int fds[2]) __KOS_NOTHROW;

__KOS_END_C
#endif //C_SYS_SOCKET_H
