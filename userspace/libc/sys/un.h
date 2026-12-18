#ifndef C_SYS_UN_H
#define C_SYS_UN_H

// Unix-domain socket addresses. KOS has no Unix-domain sockets (socket()
// gives EAFNOSUPPORT for AF_UNIX); this is so code that mentions them
// compiles.

#include "socket.h"

struct sockaddr_un {
    sa_family_t sun_family;
    char sun_path[108];
};

#endif //C_SYS_UN_H
