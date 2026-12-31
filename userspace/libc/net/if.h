#ifndef C_NET_IF_H
#define C_NET_IF_H

#include "../__kos_c.h"
__KOS_BEGIN_C

// Network interfaces (socket.c). KOS has two: its network card, named
// "eth0" with index 1, and the loopback, "lo" with index 2. The ioctls that query and configure interfaces on
// Unix (SIOCGIFCONF and the rest) are defined, but ioctl fails with
// ENOTTY for them: use if_nameindex.

__KOS_END_C
#include "../sys/socket.h"
__KOS_BEGIN_C

#define IF_NAMESIZE 16
#define IFNAMSIZ IF_NAMESIZE

// Interface flags (struct ifreq's ifr_flags).
#define IFF_UP 0x1
#define IFF_BROADCAST 0x2
#define IFF_LOOPBACK 0x8
#define IFF_POINTOPOINT 0x10
#define IFF_RUNNING 0x40
#define IFF_MULTICAST 0x1000
#define IFHWADDRLEN 6

// The interface ioctls (Linux's numbers; KOS's ioctl doesn't do them).
#define SIOCGIFCONF 0x8912
#define SIOCGIFFLAGS 0x8913
#define SIOCGIFADDR 0x8915
#define SIOCGIFBRDADDR 0x8919
#define SIOCGIFNETMASK 0x891b
#define SIOCGIFMTU 0x8921
#define SIOCGIFHWADDR 0x8927
#define SIOCGIFINDEX 0x8933
#define SIOCSIFFLAGS 0x8914
#define SIOCSIFADDR 0x8916
#define SIOCSIFBRDADDR 0x891a
#define SIOCSIFNETMASK 0x891c
#define SIOCSIFMTU 0x8922
#define SIOCSIFHWADDR 0x8924

struct ifreq {
    char ifr_name[IFNAMSIZ];
    union {
        struct sockaddr ifru_addr;
        struct sockaddr ifru_dstaddr;
        struct sockaddr ifru_broadaddr;
        struct sockaddr ifru_netmask;
        struct sockaddr ifru_hwaddr;
        short ifru_flags;
        int ifru_ivalue;
        int ifru_mtu;
    } ifr_ifru;
};
#define ifr_addr ifr_ifru.ifru_addr
#define ifr_dstaddr ifr_ifru.ifru_dstaddr
#define ifr_broadaddr ifr_ifru.ifru_broadaddr
#define ifr_netmask ifr_ifru.ifru_netmask
#define ifr_hwaddr ifr_ifru.ifru_hwaddr
#define ifr_flags ifr_ifru.ifru_flags
#define ifr_ifindex ifr_ifru.ifru_ivalue
#define ifr_mtu ifr_ifru.ifru_mtu

struct ifconf {
    int ifc_len;
    union {
        char* ifcu_buf;
        struct ifreq* ifcu_req;
    } ifc_ifcu;
};
#define ifc_buf ifc_ifcu.ifcu_buf
#define ifc_req ifc_ifcu.ifcu_req

struct if_nameindex {
    unsigned int if_index;
    char* if_name;
};

// An interface's index from its name, 0 if there's none by that name;
// the name from the index (into buf, IF_NAMESIZE bytes), NULL with ENXIO
// if there's none.
unsigned int if_nametoindex(const char* name) __KOS_NOTHROW;
char* if_indextoname(unsigned int index, char* buf) __KOS_NOTHROW;
// Every interface, ending with {0, NULL}; give it back with
// if_freenameindex. NULL with ENOMEM if memory ran out.
struct if_nameindex* if_nameindex(void);
void if_freenameindex(struct if_nameindex* list) __KOS_NOTHROW;

__KOS_END_C
#endif //C_NET_IF_H
