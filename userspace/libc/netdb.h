#ifndef C_NETDB_H
#define C_NETDB_H

#include "__kos_c.h"
__KOS_BEGIN_C

// Looking up hosts (socket.c), through the kernel's DNS resolver: IPv4
// only. Services are only numbers, and a few well-known names.

__KOS_END_C
#include "netinet/in.h"
__KOS_BEGIN_C

struct addrinfo {
    int ai_flags;
    int ai_family;
    int ai_socktype;
    int ai_protocol;
    socklen_t ai_addrlen;
    struct sockaddr* ai_addr;
    char* ai_canonname;
    struct addrinfo* ai_next;
};

struct hostent {
    char* h_name;
    char** h_aliases;
    int h_addrtype;
    int h_length;
    char** h_addr_list;
};
#define h_addr h_addr_list[0]

struct servent {
    char* s_name;
    char** s_aliases;
    int s_port;   // network order
    char* s_proto;
};

struct protoent {
    char* p_name;
    char** p_aliases;
    int p_proto;
};

#define AI_PASSIVE 0x01
#define AI_CANONNAME 0x02
#define AI_NUMERICHOST 0x04
#define AI_V4MAPPED 0x08
#define AI_ALL 0x10
#define AI_ADDRCONFIG 0x20
#define AI_NUMERICSERV 0x400

#define NI_NUMERICHOST 1
#define NI_NUMERICSERV 2
#define NI_NOFQDN 4
#define NI_NAMEREQD 8
#define NI_DGRAM 16
#define NI_MAXHOST 1025
#define NI_MAXSERV 32

#define EAI_BADFLAGS -1
#define EAI_NONAME -2
#define EAI_AGAIN -3
#define EAI_FAIL -4
#define EAI_FAMILY -6
#define EAI_SOCKTYPE -7
#define EAI_SERVICE -8
#define EAI_MEMORY -10
#define EAI_SYSTEM -11
#define EAI_OVERFLOW -12

#define HOST_NOT_FOUND 1
#define TRY_AGAIN 2
#define NO_RECOVERY 3
#define NO_DATA 4
#define NO_ADDRESS NO_DATA

extern int h_errno;

// host (a name or "a.b.c.d"; NULL for any/loopback) and service (a port
// number or name) as a list of IPv4 addresses, one per socket type asked
// for. 0, or an EAI_* error (gai_strerror says it in words).
int getaddrinfo(const char* host, const char* service, const struct addrinfo* hints, struct addrinfo** out) __KOS_NOTHROW;
void freeaddrinfo(struct addrinfo* list) __KOS_NOTHROW;
const char* gai_strerror(int error) __KOS_NOTHROW;
// The address as text (always numeric; no reverse lookups) and the port.
int getnameinfo(const struct sockaddr* addr, socklen_t len, char* host, socklen_t hostlen, char* serv, socklen_t servlen, int flags) __KOS_NOTHROW;
// host's address, in a struct the next call reuses; NULL with h_errno.
struct hostent* gethostbyname(const char* name);
struct hostent* gethostbyaddr(const void* addr, socklen_t len, int type);
struct servent* getservbyname(const char* name, const char* proto);
struct servent* getservbyport(int port, const char* proto);
struct protoent* getprotobyname(const char* name);
struct protoent* getprotobynumber(int proto);

__KOS_END_C
#endif //C_NETDB_H
