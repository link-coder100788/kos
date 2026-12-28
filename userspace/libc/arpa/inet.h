#ifndef C_ARPA_INET_H
#define C_ARPA_INET_H

#include "../__kos_c.h"
__KOS_BEGIN_C

// IPv4 addresses as text (socket.c).

__KOS_END_C
#include "../netinet/in.h"
__KOS_BEGIN_C

// "a.b.c.d" as an address (network order), or INADDR_NONE.
in_addr_t inet_addr(const char* text) __KOS_NOTHROW;
// The same into *out: 1, or 0 if it isn't one.
int inet_aton(const char* text, struct in_addr* out) __KOS_NOTHROW;
// The address as "a.b.c.d", in a buffer the next call reuses.
char* inet_ntoa(struct in_addr addr) __KOS_NOTHROW;
// AF_INET only: 1, 0 if text isn't an address, -1 (EAFNOSUPPORT) for
// another family.
int inet_pton(int af, const char* text, void* out) __KOS_NOTHROW;
// AF_INET only: buf, or NULL (ENOSPC, EAFNOSUPPORT).
const char* inet_ntop(int af, const void* addr, char* buf, socklen_t size) __KOS_NOTHROW;

__KOS_END_C
#endif //C_ARPA_INET_H
