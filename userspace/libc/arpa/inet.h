#ifndef C_ARPA_INET_H
#define C_ARPA_INET_H

// IPv4 addresses as text (socket.c).

#include "../netinet/in.h"

// "a.b.c.d" as an address (network order), or INADDR_NONE.
in_addr_t inet_addr(const char* text);
// The same into *out: 1, or 0 if it isn't one.
int inet_aton(const char* text, struct in_addr* out);
// The address as "a.b.c.d", in a buffer the next call reuses.
char* inet_ntoa(struct in_addr addr);
// AF_INET only: 1, 0 if text isn't an address, -1 (EAFNOSUPPORT) for
// another family.
int inet_pton(int af, const char* text, void* out);
// AF_INET only: buf, or NULL (ENOSPC, EAFNOSUPPORT).
const char* inet_ntop(int af, const void* addr, char* buf, socklen_t size);

#endif //C_ARPA_INET_H
