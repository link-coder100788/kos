#ifndef C_NETINET_IN_H
#define C_NETINET_IN_H

#include "../__kos_c.h"
__KOS_BEGIN_C

// Internet addresses (socket.c). Addresses and ports in these structs are
// in network byte order (big-endian): use htons, htonl and friends.

__KOS_END_C
#include <stdint.h>
__KOS_BEGIN_C
__KOS_END_C
#include "../sys/socket.h"
__KOS_BEGIN_C

typedef uint16_t in_port_t;
typedef uint32_t in_addr_t;

struct in_addr {
    in_addr_t s_addr;
};

struct sockaddr_in {
    sa_family_t sin_family;  // AF_INET
    in_port_t sin_port;
    struct in_addr sin_addr;
    unsigned char sin_zero[8];
};

struct in6_addr {
    unsigned char s6_addr[16];
};

struct sockaddr_in6 {
    sa_family_t sin6_family;
    in_port_t sin6_port;
    uint32_t sin6_flowinfo;
    struct in6_addr sin6_addr;
    uint32_t sin6_scope_id;
};

#define IPPROTO_IP 0
#define IPPROTO_ICMP 1
#define IPPROTO_TCP 6
#define IPPROTO_UDP 17
#define IPPROTO_ICMPV6 58
#define IPV6_CHECKSUM 7
#define IPPROTO_IPV6 41
#define IPPROTO_RAW 255

#define INADDR_ANY ((in_addr_t)0x00000000)
#define INADDR_BROADCAST ((in_addr_t)0xffffffff)
#define INADDR_NONE ((in_addr_t)0xffffffff)
#define INADDR_LOOPBACK ((in_addr_t)0x7f000001)

#define INET_ADDRSTRLEN 16
#define INET6_ADDRSTRLEN 46

#define IP_TOS 1
#define IP_TTL 2
#define IP_MULTICAST_IF 32
#define IP_MULTICAST_TTL 33
#define IP_MULTICAST_LOOP 34
#define IP_ADD_MEMBERSHIP 35
#define IP_DROP_MEMBERSHIP 36
#define IPV6_UNICAST_HOPS 16
#define IPV6_MULTICAST_IF 17
#define IPV6_MULTICAST_HOPS 18
#define IPV6_MULTICAST_LOOP 19
#define IPV6_TCLASS 67
// Source-specific multicast (KOS has no multicast: setsockopt fails).
#define IP_UNBLOCK_SOURCE 37
#define IP_BLOCK_SOURCE 38
#define IP_ADD_SOURCE_MEMBERSHIP 39
#define IP_DROP_SOURCE_MEMBERSHIP 40
#define MCAST_JOIN_GROUP 42
#define MCAST_BLOCK_SOURCE 43
#define MCAST_UNBLOCK_SOURCE 44
#define MCAST_LEAVE_GROUP 45
#define MCAST_JOIN_SOURCE_GROUP 46
#define MCAST_LEAVE_SOURCE_GROUP 47
#define IPV6_JOIN_GROUP 20
#define IPV6_LEAVE_GROUP 21
#define IPV6_ADD_MEMBERSHIP IPV6_JOIN_GROUP
#define IPV6_DROP_MEMBERSHIP IPV6_LEAVE_GROUP
#define IPV6_V6ONLY 26

// Joining a multicast group (setsockopt IP_ADD_MEMBERSHIP /
// IPV6_JOIN_GROUP): KOS's network has no multicast, so those fail with
// ENOPROTOOPT.
struct ip_mreq {
    struct in_addr imr_multiaddr;   // the group
    struct in_addr imr_interface;   // the local interface's address
};
struct ipv6_mreq {
    struct in6_addr ipv6mr_multiaddr;
    unsigned int ipv6mr_interface;
};

// The old address classes, by the top bits of a host-order address, and
// each class's network mask.
#define IN_CLASSA(a) ((((in_addr_t)(a)) & 0x80000000) == 0)
#define IN_CLASSA_NET 0xff000000
#define IN_CLASSA_NSHIFT 24
#define IN_CLASSA_HOST 0x00ffffff
#define IN_CLASSB(a) ((((in_addr_t)(a)) & 0xc0000000) == 0x80000000)
#define IN_CLASSB_NET 0xffff0000
#define IN_CLASSB_NSHIFT 16
#define IN_CLASSB_HOST 0x0000ffff
#define IN_CLASSC(a) ((((in_addr_t)(a)) & 0xe0000000) == 0xc0000000)
#define IN_CLASSC_NET 0xffffff00
#define IN_CLASSC_NSHIFT 8
#define IN_CLASSC_HOST 0x000000ff
#define IN_MULTICAST(a) ((((in_addr_t)(a)) & 0xf0000000) == 0xe0000000)

// Tests on IPv6 addresses (const struct in6_addr*), byte by byte.
#define IN6_ARE_ADDR_EQUAL(a, b) __kos_in6_equal((a), (b))
#define IN6_IS_ADDR_UNSPECIFIED(a) __kos_in6_is((a), 0)
#define IN6_IS_ADDR_LOOPBACK(a) __kos_in6_is((a), 1)
#define IN6_IS_ADDR_MULTICAST(a) ((a)->s6_addr[0] == 0xff)
#define IN6_IS_ADDR_LINKLOCAL(a) ((a)->s6_addr[0] == 0xfe && ((a)->s6_addr[1] & 0xc0) == 0x80)
#define IN6_IS_ADDR_SITELOCAL(a) ((a)->s6_addr[0] == 0xfe && ((a)->s6_addr[1] & 0xc0) == 0xc0)
#define IN6_IS_ADDR_V4MAPPED(a) __kos_in6_v4((a), 0xff)
#define IN6_IS_ADDR_V4COMPAT(a) (__kos_in6_v4((a), 0) && !__kos_in6_is((a), 0) && !__kos_in6_is((a), 1))
static inline int __kos_in6_equal(const struct in6_addr* a, const struct in6_addr* b) {
    for (int i = 0; i < 16; i++) if (a->s6_addr[i] != b->s6_addr[i]) return 0;
    return 1;
}
// Whether a is :: (last 0) or ::1 (last 1).
static inline int __kos_in6_is(const struct in6_addr* a, int last) {
    for (int i = 0; i < 15; i++) if (a->s6_addr[i]) return 0;
    return a->s6_addr[15] == last;
}
// Whether a is ten zero bytes, then two `mark` bytes (0xff: ::ffff:a.b.c.d).
static inline int __kos_in6_v4(const struct in6_addr* a, int mark) {
    for (int i = 0; i < 10; i++) if (a->s6_addr[i]) return 0;
    return a->s6_addr[10] == mark && a->s6_addr[11] == mark;
}

extern const struct in6_addr in6addr_any;
extern const struct in6_addr in6addr_loopback;

uint16_t htons(uint16_t x) __KOS_NOTHROW;
uint16_t ntohs(uint16_t x) __KOS_NOTHROW;
uint32_t htonl(uint32_t x) __KOS_NOTHROW;
uint32_t ntohl(uint32_t x) __KOS_NOTHROW;

struct ip_mreq_source {
    struct in_addr imr_multiaddr;
    struct in_addr imr_interface;
    struct in_addr imr_sourceaddr;
};

struct group_source_req {
    uint32_t gsr_interface;
    struct sockaddr_storage gsr_group;
    struct sockaddr_storage gsr_source;
};

__KOS_END_C
#endif //C_NETINET_IN_H
