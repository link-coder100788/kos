#ifndef C_IFADDRS_H
#define C_IFADDRS_H

// The network interfaces' addresses (linux.c). KOS doesn't list them yet:
// getifaddrs gives an empty list.

#include "__kos_c.h"
__KOS_BEGIN_C

__KOS_END_C
#include "sys/socket.h"
__KOS_BEGIN_C

struct ifaddrs {
    struct ifaddrs* ifa_next;
    char* ifa_name;
    unsigned int ifa_flags;
    struct sockaddr* ifa_addr;
    struct sockaddr* ifa_netmask;
    struct sockaddr* ifa_broadaddr;
    void* ifa_data;
};
#define ifa_dstaddr ifa_broadaddr

int getifaddrs(struct ifaddrs** list) __KOS_NOTHROW;
void freeifaddrs(struct ifaddrs* list) __KOS_NOTHROW;

__KOS_END_C
#endif // C_IFADDRS_H
