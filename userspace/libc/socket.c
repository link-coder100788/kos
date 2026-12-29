// BSD sockets (sys/socket.h), addresses (netinet/in.h, arpa/inet.h) and
// host lookups (netdb.h), over the kernel's socket descriptors (syscall
// 17's SOCKET...SHUTDOWN) and its DNS resolver (syscall 12's RESOLVE).
// The kernel takes IPv4 addresses as a number, a << 24 | b << 16 | c << 8
// | d, and ports as plain numbers.

#include "sys/socket.h"
#include "netinet/in.h"
#include "netinet/tcp.h"
#include "arpa/inet.h"
#include "netdb.h"
#include "net/if.h"
#include "unistd.h"
#include "sys/stat.h"
#include "fcntl.h"
#include "stdio.h"
#include "stdlib.h"
#include "string.h"
#include "errno.h"
#include "sys.h"
#include "syscall.h"

int __kos_failed(void);
int __kos_nonblocking(int fd);
void __kos_set_nonblocking(int fd, int on);

// Each socket descriptor's type (SOCK_STREAM or SOCK_DGRAM), for SO_TYPE.
static unsigned char sock_types[256];

static void set_type(int fd, int type) {
    if (fd >= 0 && fd < 256) sock_types[fd] = (unsigned char)type;
}

#define KFAIL ((uint64_t)-1)
#define KAGAIN ((uint64_t)-2)

// What the kernel writes for an address: {address, port}.
struct kaddr {
    uint64_t addr;
    uint64_t port;
};

uint16_t htons(uint16_t x) {
    return (uint16_t)(x << 8 | x >> 8);
}

uint16_t ntohs(uint16_t x) {
    return htons(x);
}

uint32_t htonl(uint32_t x) {
    return (x << 24) | ((x << 8) & 0xff0000) | ((x >> 8) & 0xff00) | (x >> 24);
}

uint32_t ntohl(uint32_t x) {
    return htonl(x);
}

const struct in6_addr in6addr_any = {{0}};
const struct in6_addr in6addr_loopback = {{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1}};

// sockaddr_in -> the kernel's address and port. -1 with errno if it isn't
// an AF_INET address.
static int from_sockaddr(const struct sockaddr* sa, socklen_t len, uint64_t* addr, uint64_t* port) {
    if (!sa || len < sizeof(struct sockaddr_in)) {
        errno = EINVAL;
        return -1;
    }
    if (sa->sa_family != AF_INET) {
        errno = EAFNOSUPPORT;
        return -1;
    }
    const struct sockaddr_in* in = (const struct sockaddr_in*)sa;
    *addr = ntohl(in->sin_addr.s_addr);
    *port = ntohs(in->sin_port);
    return 0;
}

// The kernel's address -> *sa (as much as *len has room for), setting *len.
static void to_sockaddr(const struct kaddr* k, struct sockaddr* sa, socklen_t* len) {
    if (!sa || !len) return;
    struct sockaddr_in in;
    memset(&in, 0, sizeof in);
    in.sin_family = AF_INET;
    in.sin_port = htons((uint16_t)k->port);
    in.sin_addr.s_addr = htonl((uint32_t)k->addr);
    size_t n = *len < sizeof in ? *len : sizeof in;
    memcpy(sa, &in, n);
    *len = sizeof in;
}

// ---- sockets ---------------------------------------------------------------------------

int __kos_set_cloexec(int fd, int on);

int socket(int domain, int type, int protocol) {
    if (domain != AF_INET) {
        errno = EAFNOSUPPORT;
        return -1;
    }
    int kind = type & ~(SOCK_NONBLOCK | SOCK_CLOEXEC);
    if (kind != SOCK_STREAM && kind != SOCK_DGRAM) {
        errno = EPROTONOSUPPORT;
        return -1;
    }
    if (protocol && !(kind == SOCK_STREAM && protocol == IPPROTO_TCP) && !(kind == SOCK_DGRAM && protocol == IPPROTO_UDP)) {
        errno = EPROTONOSUPPORT;
        return -1;
    }
    uint64_t fd = KOS_SVC(0x11, 10, kind == SOCK_STREAM ? 1 : 2, 0, 0, 0, 0);
    if (fd == KFAIL) return __kos_failed();
    __kos_set_nonblocking((int)fd, type & SOCK_NONBLOCK);
    if (type & SOCK_CLOEXEC) __kos_set_cloexec((int)fd, 1);
    set_type((int)fd, kind);
    return (int)fd;
}

int bind(int fd, const struct sockaddr* addr, socklen_t len) {
    uint64_t a, port;
    if (from_sockaddr(addr, len, &a, &port) < 0) return -1;
    return KOS_SVC(0x11, 11, fd, port, 0, 0, 0) == KFAIL ? __kos_failed() : 0;
}

int listen(int fd, int backlog) {
    (void)backlog;
    return KOS_SVC(0x11, 12, fd, 0, 0, 0, 0) == KFAIL ? __kos_failed() : 0;
}

int connect(int fd, const struct sockaddr* addr, socklen_t len) {
    uint64_t a, port;
    if (from_sockaddr(addr, len, &a, &port) < 0) return -1;
    return KOS_SVC(0x11, 13, fd, a, port, 0, 0) == KFAIL ? __kos_failed() : 0;
}

int accept4(int fd, struct sockaddr* addr, socklen_t* len, int flags) {
    struct kaddr from = {0, 0};
    uint64_t r = KOS_SVC(0x11, 14, fd, &from, __kos_nonblocking(fd), 0, 0);
    if (r == KAGAIN) {
        errno = EAGAIN;
        return -1;
    }
    if (r == KFAIL) return __kos_failed();
    to_sockaddr(&from, addr, len);
    __kos_set_nonblocking((int)r, flags & SOCK_NONBLOCK);
    if (flags & SOCK_CLOEXEC) __kos_set_cloexec((int)r, 1);
    set_type((int)r, SOCK_STREAM);
    return (int)r;
}

int accept(int fd, struct sockaddr* addr, socklen_t* len) {
    return accept4(fd, addr, len, 0);
}

ssize_t sendto(int fd, const void* buf, size_t n, int flags, const struct sockaddr* to, socklen_t len) {
    uint64_t a = 0, port = 0;
    if (to && from_sockaddr(to, len, &a, &port) < 0) return -1;
    if (!to && (flags & MSG_DONTWAIT || __kos_nonblocking(fd))) {
        // A non-blocking send to where connect pointed: write does that.
        int was = __kos_nonblocking(fd);
        __kos_set_nonblocking(fd, 1);
        ssize_t r = write(fd, buf, n);
        __kos_set_nonblocking(fd, was);
        return r;
    }
    uint64_t r = KOS_SVC(0x11, 15, fd, buf, n, a, port);
    if (r == KAGAIN) {
        errno = EAGAIN;
        return -1;
    }
    if (r == KFAIL) {
        __kos_failed();
        if (errno == ECONNRESET) errno = EPIPE;
        return -1;
    }
    return (ssize_t)r;
}

ssize_t send(int fd, const void* buf, size_t n, int flags) {
    return sendto(fd, buf, n, flags, NULL, 0);
}

ssize_t recvfrom(int fd, void* buf, size_t n, int flags, struct sockaddr* from, socklen_t* len) {
    struct kaddr k = {0, 0};
    int dont_wait = (flags & MSG_DONTWAIT) || __kos_nonblocking(fd);
    uint64_t r = KOS_SVC(0x11, 16, fd, buf, n, &k, dont_wait);
    if (r == KAGAIN) {
        errno = EAGAIN;
        return -1;
    }
    if (r == KFAIL) return __kos_failed();
    to_sockaddr(&k, from, len);
    return (ssize_t)r;
}

ssize_t recv(int fd, void* buf, size_t n, int flags) {
    return recvfrom(fd, buf, n, flags, NULL, NULL);
}

// The bytes of msg's iovecs, in one malloc (NULL with errno if memory ran
// out); *len is how many.
static char* gather(const struct msghdr* msg, size_t* len) {
    *len = 0;
    for (size_t i = 0; i < msg->msg_iovlen; i++) *len += msg->msg_iov[i].iov_len;
    char* buf = malloc(*len ? *len : 1);
    if (!buf) {
        errno = ENOBUFS;
        return NULL;
    }
    size_t at = 0;
    for (size_t i = 0; i < msg->msg_iovlen; i++) {
        memcpy(buf + at, msg->msg_iov[i].iov_base, msg->msg_iov[i].iov_len);
        at += msg->msg_iov[i].iov_len;
    }
    return buf;
}

// Copies r bytes of buf out into msg's iovecs.
static void scatter(const struct msghdr* msg, const char* buf, size_t r) {
    size_t at = 0;
    for (size_t i = 0; i < msg->msg_iovlen && at < r; i++) {
        size_t k = msg->msg_iov[i].iov_len < r - at ? msg->msg_iov[i].iov_len : r - at;
        memcpy(msg->msg_iov[i].iov_base, buf + at, k);
        at += k;
    }
}

#define MAX_RIGHTS 64

ssize_t sendmsg(int fd, const struct msghdr* msg, int flags) {
    // The descriptors in its SCM_RIGHTS messages.
    int fds[MAX_RIGHTS];
    int nfds = 0;
    struct msghdr m = *msg;
    for (struct cmsghdr* c = CMSG_FIRSTHDR(&m); c; c = CMSG_NXTHDR(&m, c)) {
        if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS) {
            errno = EOPNOTSUPP;
            return -1;
        }
        int n = (int)((c->cmsg_len - CMSG_LEN(0)) / sizeof(int));
        if (nfds + n > MAX_RIGHTS) {
            errno = ETOOMANYREFS;
            return -1;
        }
        memcpy(fds + nfds, CMSG_DATA(c), n * sizeof(int));
        nfds += n;
    }
    size_t len;
    char* buf = gather(msg, &len);
    if (!buf) return -1;
    ssize_t r;
    if (nfds == 0) {
        r = sendto(fd, buf, len, flags, msg->msg_name, msg->msg_namelen);
    } else {
        int dont_wait = (flags & MSG_DONTWAIT) || __kos_nonblocking(fd);
        uint64_t k = KOS_SVC(0x11, 27, fd, buf, len, fds, (uint64_t)nfds | (uint64_t)dont_wait << 32);
        if (k == KAGAIN) {
            errno = EAGAIN;
            r = -1;
        } else {
            r = k == KFAIL ? __kos_failed() : (ssize_t)k;
        }
    }
    free(buf);
    return r;
}

ssize_t recvmsg(int fd, struct msghdr* msg, int flags) {
    size_t len = 0;
    for (size_t i = 0; i < msg->msg_iovlen; i++) len += msg->msg_iov[i].iov_len;
    char* buf = malloc(len ? len : 1);
    if (!buf) {
        errno = ENOBUFS;
        return -1;
    }
    // Room for descriptors: what fits in one SCM_RIGHTS message there.
    int room = 0;
    if (msg->msg_control && msg->msg_controllen >= CMSG_LEN(sizeof(int)))
        room = (int)((msg->msg_controllen - CMSG_LEN(0)) / sizeof(int));
    if (room > MAX_RIGHTS) room = MAX_RIGHTS;
    ssize_t r;
    int got = 0, truncated = 0;
    if (room == 0) {
        r = recvfrom(fd, buf, len, flags, msg->msg_name, msg->msg_name ? &msg->msg_namelen : NULL);
    } else {
        int fds[MAX_RIGHTS + 1];
        int dont_wait = (flags & MSG_DONTWAIT) || __kos_nonblocking(fd);
        uint64_t k = KOS_SVC(0x11, 28, fd, buf, len, fds, (uint64_t)room | (uint64_t)dont_wait << 32);
        if (k == KAGAIN) {
            errno = EAGAIN;
            r = -1;
        } else {
            r = k == KFAIL ? __kos_failed() : (ssize_t)k;
        }
        while (r >= 0 && fds[got] >= 0) got++;
        truncated = r >= 0 && fds[got] == -2;
        if (got > 0) {
            struct cmsghdr* c = (struct cmsghdr*)msg->msg_control;
            c->cmsg_len = CMSG_LEN(got * sizeof(int));
            c->cmsg_level = SOL_SOCKET;
            c->cmsg_type = SCM_RIGHTS;
            memcpy(CMSG_DATA(c), fds, got * sizeof(int));
            if (flags & MSG_CMSG_CLOEXEC)
                for (int i = 0; i < got; i++) __kos_set_cloexec(fds[i], 1);
        }
        if (msg->msg_name) msg->msg_namelen = 0;
    }
    if (r > 0) scatter(msg, buf, (size_t)r);
    free(buf);
    msg->msg_controllen = got > 0 ? CMSG_SPACE(got * sizeof(int)) : 0;
    // More came than fitted: those were closed.
    msg->msg_flags = truncated ? MSG_CTRUNC : 0;
    return r;
}

static int name_of(int fd, struct sockaddr* addr, socklen_t* len, int peer) {
    struct kaddr k = {0, 0};
    if (KOS_SVC(0x11, 17, fd, &k, peer, 0, 0) == KFAIL) return __kos_failed();
    to_sockaddr(&k, addr, len);
    return 0;
}

int getsockname(int fd, struct sockaddr* addr, socklen_t* len) {
    return name_of(fd, addr, len, 0);
}

int getpeername(int fd, struct sockaddr* addr, socklen_t* len) {
    return name_of(fd, addr, len, 1);
}

int shutdown(int fd, int how) {
    if (how < SHUT_RD || how > SHUT_RDWR) {
        errno = EINVAL;
        return -1;
    }
    return KOS_SVC(0x11, 19, fd, how, 0, 0, 0) == KFAIL ? __kos_failed() : 0;
}

static int is_socket(int fd) {
    struct stat st;
    if (fstat(fd, &st) < 0) return 0;
    if (!S_ISSOCK(st.st_mode)) {
        errno = ENOTSOCK;
        return 0;
    }
    return 1;
}

int setsockopt(int fd, int level, int name, const void* value, socklen_t len) {
    (void)value, (void)len;
    if (!is_socket(fd)) return -1;
    // No multicast: say so, rather than join a group nothing will arrive on.
    if ((level == IPPROTO_IP && name == IP_ADD_MEMBERSHIP) || (level == IPPROTO_IPV6 && name == IPV6_JOIN_GROUP)) {
        errno = ENOPROTOOPT;
        return -1;
    }
    return 0;
}

int getsockopt(int fd, int level, int name, void* value, socklen_t* len) {
    if (!is_socket(fd)) return -1;
    int v = 0;
    if (level == SOL_SOCKET) {
        switch (name) {
            case SO_TYPE: v = fd < 256 && sock_types[fd] ? sock_types[fd] : SOCK_STREAM; break;
            case SO_ERROR: v = 0; break;
            case SO_SNDBUF:
            case SO_RCVBUF: v = 256 * 1024; break;
            default: v = 0; break;
        }
    }
    if (*len >= sizeof v) {
        memcpy(value, &v, sizeof v);
        *len = sizeof v;
    } else if (*len > 0) {
        memcpy(value, &v, *len);
    }
    return 0;
}

int socketpair(int domain, int type, int protocol, int fds[2]) {
    if (domain != AF_UNIX) {
        errno = EAFNOSUPPORT;
        return -1;
    }
    int kind = type & ~(SOCK_NONBLOCK | SOCK_CLOEXEC);
    if (kind != SOCK_STREAM || protocol != 0) {
        errno = EPROTONOSUPPORT;
        return -1;
    }
    if (KOS_SVC(0x11, 26, fds, 0, 0, 0, 0) == KFAIL) return __kos_failed();
    for (int i = 0; i < 2; i++) {
        __kos_set_nonblocking(fds[i], type & SOCK_NONBLOCK);
        if (type & SOCK_CLOEXEC) __kos_set_cloexec(fds[i], 1);
        set_type(fds[i], SOCK_STREAM);
    }
    return 0;
}

// ---- addresses as text -------------------------------------------------------------

int inet_aton(const char* text, struct in_addr* out) {
    unsigned long parts[4];
    int n = 0;
    const char* p = text;
    while (n < 4) {
        if (*p < '0' || *p > '9') return 0;
        char* end;
        parts[n++] = strtoul(p, &end, 0);
        p = end;
        if (*p != '.') break;
        p++;
    }
    if (*p) return 0;
    uint32_t a;
    switch (n) {
        case 1: a = (uint32_t)parts[0]; break;
        case 2: if (parts[0] > 255 || parts[1] > 0xffffff) return 0; a = parts[0] << 24 | parts[1]; break;
        case 3: if (parts[0] > 255 || parts[1] > 255 || parts[2] > 0xffff) return 0; a = parts[0] << 24 | parts[1] << 16 | parts[2]; break;
        case 4:
            for (int i = 0; i < 4; i++)
                if (parts[i] > 255) return 0;
            a = parts[0] << 24 | parts[1] << 16 | parts[2] << 8 | parts[3];
            break;
        default: return 0;
    }
    if (out) out->s_addr = htonl(a);
    return 1;
}

in_addr_t inet_addr(const char* text) {
    struct in_addr a;
    return inet_aton(text, &a) ? a.s_addr : INADDR_NONE;
}

char* inet_ntoa(struct in_addr addr) {
    static char buf[INET_ADDRSTRLEN];
    uint32_t a = ntohl(addr.s_addr);
    snprintf(buf, sizeof buf, "%u.%u.%u.%u", a >> 24, (a >> 16) & 255, (a >> 8) & 255, a & 255);
    return buf;
}

int inet_pton(int af, const char* text, void* out) {
    if (af != AF_INET) {
        errno = EAFNOSUPPORT;
        return -1;
    }
    // Only the dotted quad, as inet_pton wants.
    int dots = 0;
    for (const char* p = text; *p; p++) {
        if (*p == '.') dots++;
        else if (*p < '0' || *p > '9') return 0;
    }
    if (dots != 3) return 0;
    struct in_addr a;
    if (!inet_aton(text, &a)) return 0;
    memcpy(out, &a, sizeof a);
    return 1;
}

const char* inet_ntop(int af, const void* addr, char* buf, socklen_t size) {
    if (af != AF_INET) {
        errno = EAFNOSUPPORT;
        return NULL;
    }
    struct in_addr a;
    memcpy(&a, addr, sizeof a);
    const char* text = inet_ntoa(a);
    if (strlen(text) >= size) {
        errno = ENOSPC;
        return NULL;
    }
    strcpy(buf, text);
    return buf;
}

// ---- looking up hosts ----------------------------------------------------------------

// Weak: software that defines its own h_errno (erl_interface does, on
// systems without gethostbyname_r) gets one variable, not a clash.
__attribute__((weak)) int h_errno;

// host's IPv4 address (host order) into *out: a number, "localhost", or a
// name for the kernel's resolver. 0, or an EAI_* error.
static int lookup(const char* host, uint32_t* out) {
    struct in_addr a;
    if (inet_aton(host, &a)) {
        *out = ntohl(a.s_addr);
        return 0;
    }
    if (!strcmp(host, "localhost") || !strcmp(host, "localhost.localdomain")) {
        *out = INADDR_LOOPBACK;
        return 0;
    }
    uint64_t r = KOS_SVC(0xc, 16, host, 0, 0, 0, 0);
    if (r == KFAIL) {
        const char* why = last_error();
        return strstr(why, "no network") ? EAI_AGAIN : EAI_NONAME;
    }
    *out = (uint32_t)r;
    return 0;
}

static const struct {
    const char* name;
    int port;
} services[] = {
    {"echo", 7}, {"ftp", 21}, {"ssh", 22}, {"telnet", 23}, {"smtp", 25}, {"domain", 53},
    {"http", 80}, {"pop3", 110}, {"ntp", 123}, {"imap", 143}, {"https", 443},
    {"epmd", 4369}, {NULL, 0},
};

static int service_port(const char* name) {
    for (int i = 0; services[i].name; i++)
        if (!strcmp(services[i].name, name)) return services[i].port;
    return -1;
}

int getaddrinfo(const char* host, const char* service, const struct addrinfo* hints, struct addrinfo** out) {
    int family = hints ? hints->ai_family : AF_UNSPEC;
    int socktype = hints ? hints->ai_socktype : 0;
    int flags = hints ? hints->ai_flags : 0;
    if (family != AF_UNSPEC && family != AF_INET) return EAI_FAMILY;
    if (socktype && socktype != SOCK_STREAM && socktype != SOCK_DGRAM) return EAI_SOCKTYPE;
    if (!host && !service) return EAI_NONAME;
    int port = 0;
    if (service && *service) {
        char* end;
        long n = strtol(service, &end, 10);
        if (!*end && n >= 0 && n <= 65535) port = (int)n;
        else if (flags & AI_NUMERICSERV || (port = service_port(service)) < 0) return EAI_SERVICE;
    }
    uint32_t addr;
    if (!host) {
        addr = flags & AI_PASSIVE ? INADDR_ANY : INADDR_LOOPBACK;
    } else {
        struct in_addr a;
        if (flags & AI_NUMERICHOST && !inet_aton(host, &a)) return EAI_NONAME;
        int e = lookup(host, &addr);
        if (e) return e;
    }
    // One entry per socket type: both if none was asked for.
    int types[2] = {socktype ? socktype : SOCK_STREAM, socktype ? 0 : SOCK_DGRAM};
    struct addrinfo* head = NULL;
    struct addrinfo** tail = &head;
    for (int i = 0; i < 2 && types[i]; i++) {
        struct addrinfo* ai = calloc(1, sizeof *ai + sizeof(struct sockaddr_in));
        if (!ai) {
            freeaddrinfo(head);
            return EAI_MEMORY;
        }
        struct sockaddr_in* in = (struct sockaddr_in*)(ai + 1);
        in->sin_family = AF_INET;
        in->sin_port = htons((uint16_t)port);
        in->sin_addr.s_addr = htonl(addr);
        ai->ai_family = AF_INET;
        ai->ai_socktype = types[i];
        ai->ai_protocol = types[i] == SOCK_STREAM ? IPPROTO_TCP : IPPROTO_UDP;
        ai->ai_addrlen = sizeof *in;
        ai->ai_addr = (struct sockaddr*)in;
        if (flags & AI_CANONNAME && host && i == 0) ai->ai_canonname = strdup(host);
        *tail = ai;
        tail = &ai->ai_next;
    }
    *out = head;
    return 0;
}

void freeaddrinfo(struct addrinfo* list) {
    while (list) {
        struct addrinfo* next = list->ai_next;
        free(list->ai_canonname);
        free(list);
        list = next;
    }
}

const char* gai_strerror(int error) {
    switch (error) {
        case 0: return "no error";
        case EAI_BADFLAGS: return "bad flags";
        case EAI_NONAME: return "name or service not known";
        case EAI_AGAIN: return "temporary failure in name resolution";
        case EAI_FAIL: return "non-recoverable failure in name resolution";
        case EAI_FAMILY: return "address family not supported";
        case EAI_SOCKTYPE: return "socket type not supported";
        case EAI_SERVICE: return "service not known for socket type";
        case EAI_MEMORY: return "out of memory";
        case EAI_SYSTEM: return strerror(errno);
        case EAI_OVERFLOW: return "buffer too small";
        default: return "unknown error";
    }
}

int getnameinfo(const struct sockaddr* addr, socklen_t len, char* host, socklen_t hostlen, char* serv, socklen_t servlen, int flags) {
    if (!addr || len < sizeof(struct sockaddr_in) || addr->sa_family != AF_INET) return EAI_FAMILY;
    if (flags & NI_NAMEREQD) return EAI_NONAME;
    const struct sockaddr_in* in = (const struct sockaddr_in*)addr;
    if (host && hostlen) {
        if (!inet_ntop(AF_INET, &in->sin_addr, host, hostlen)) return EAI_OVERFLOW;
    }
    if (serv && servlen) {
        if (snprintf(serv, servlen, "%u", ntohs(in->sin_port)) >= (int)servlen) return EAI_OVERFLOW;
    }
    return 0;
}

static struct hostent host_entry;
static char host_name[256];
static struct in_addr host_addr;
static char* host_addrs[2];
static char* host_aliases[1];

static struct hostent* fill_host(const char* name, uint32_t addr) {
    snprintf(host_name, sizeof host_name, "%s", name);
    host_addr.s_addr = htonl(addr);
    host_addrs[0] = (char*)&host_addr;
    host_addrs[1] = NULL;
    host_aliases[0] = NULL;
    host_entry.h_name = host_name;
    host_entry.h_aliases = host_aliases;
    host_entry.h_addrtype = AF_INET;
    host_entry.h_length = 4;
    host_entry.h_addr_list = host_addrs;
    return &host_entry;
}

struct hostent* gethostbyname(const char* name) {
    uint32_t addr;
    int e = lookup(name, &addr);
    if (e) {
        h_errno = e == EAI_AGAIN ? TRY_AGAIN : HOST_NOT_FOUND;
        return NULL;
    }
    return fill_host(name, addr);
}

struct hostent* gethostbyaddr(const void* addr, socklen_t len, int type) {
    if (type != AF_INET || len != 4) {
        h_errno = HOST_NOT_FOUND;
        return NULL;
    }
    struct in_addr a;
    memcpy(&a, addr, 4);
    return fill_host(inet_ntoa(a), ntohl(a.s_addr));
}

struct servent* getservbyname(const char* name, const char* proto) {
    static struct servent s;
    static char* aliases[1];
    int port = service_port(name);
    if (port < 0) return NULL;
    s.s_name = (char*)name;
    s.s_aliases = aliases;
    s.s_port = htons((uint16_t)port);
    s.s_proto = (char*)(proto ? proto : "tcp");
    return &s;
}

struct servent* getservbyport(int port, const char* proto) {
    for (int i = 0; services[i].name; i++)
        if (htons((uint16_t)services[i].port) == port) return getservbyname(services[i].name, proto);
    return NULL;
}

static struct protoent* proto_entry(const char* name, int number) {
    static struct protoent p;
    static char* aliases[1];
    p.p_name = (char*)name;
    p.p_aliases = aliases;
    p.p_proto = number;
    return &p;
}

struct protoent* getprotobyname(const char* name) {
    if (!strcmp(name, "ip")) return proto_entry("ip", IPPROTO_IP);
    if (!strcmp(name, "icmp")) return proto_entry("icmp", IPPROTO_ICMP);
    if (!strcmp(name, "tcp")) return proto_entry("tcp", IPPROTO_TCP);
    if (!strcmp(name, "udp")) return proto_entry("udp", IPPROTO_UDP);
    return NULL;
}

struct protoent* getprotobynumber(int proto) {
    switch (proto) {
        case IPPROTO_IP: return proto_entry("ip", proto);
        case IPPROTO_ICMP: return proto_entry("icmp", proto);
        case IPPROTO_TCP: return proto_entry("tcp", proto);
        case IPPROTO_UDP: return proto_entry("udp", proto);
        default: return NULL;
    }
}

// ---- interfaces (net/if.h) --------------------------------------------------------
// KOS has two network interfaces: the network card, eth0 (index 1), and the
// loopback, lo (index 2), which is 127.0.0.0/8 and this computer's own
// address.

static const char* const if_names[] = {"eth0", "lo"};
#define N_IFS (sizeof if_names / sizeof if_names[0])

unsigned int if_nametoindex(const char* name) {
    for (unsigned int i = 0; i < N_IFS; i++) {
        if (strcmp(name, if_names[i]) == 0) return i + 1;
    }
    return 0;
}

char* if_indextoname(unsigned int index, char* buf) {
    if (index < 1 || index > N_IFS) {
        errno = ENXIO;
        return NULL;
    }
    strcpy(buf, if_names[index - 1]);
    return buf;
}

struct if_nameindex* if_nameindex(void) {
    // The list and the names in one allocation, so if_freenameindex is free().
    struct if_nameindex* list = malloc((N_IFS + 1) * sizeof *list + N_IFS * IF_NAMESIZE);
    if (!list) {
        errno = ENOMEM;
        return NULL;
    }
    char* names = (char*)(list + N_IFS + 1);
    for (unsigned int i = 0; i < N_IFS; i++) {
        strcpy(names + i * IF_NAMESIZE, if_names[i]);
        list[i].if_index = i + 1;
        list[i].if_name = names + i * IF_NAMESIZE;
    }
    list[N_IFS].if_index = 0;
    list[N_IFS].if_name = NULL;
    return list;
}

void if_freenameindex(struct if_nameindex* list) {
    free(list);
}
