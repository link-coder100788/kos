#ifndef C_SYS_UN_H
#define C_SYS_UN_H

#include "../__kos_c.h"
__KOS_BEGIN_C

// Unix-domain socket addresses. KOS's Unix-domain sockets are only the
// unnamed pairs socketpair makes (socket() gives EAFNOSUPPORT for
// AF_UNIX, so nothing binds to a path); this is so code that mentions
// addresses compiles.

__KOS_END_C
#include "socket.h"
__KOS_BEGIN_C

struct sockaddr_un {
    sa_family_t sun_family;
    char sun_path[108];
};

__KOS_END_C
#endif //C_SYS_UN_H
