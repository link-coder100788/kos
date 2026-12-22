#ifndef C_SYS_UN_H
#define C_SYS_UN_H

// Unix-domain socket addresses. KOS's Unix-domain sockets are only the
// unnamed pairs socketpair makes (socket() gives EAFNOSUPPORT for
// AF_UNIX, so nothing binds to a path); this is so code that mentions
// addresses compiles.

#include "socket.h"

struct sockaddr_un {
    sa_family_t sun_family;
    char sun_path[108];
};

#endif //C_SYS_UN_H
