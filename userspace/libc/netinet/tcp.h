#ifndef C_NETINET_TCP_H
#define C_NETINET_TCP_H

#include "../__kos_c.h"
__KOS_BEGIN_C

// TCP socket options: accepted, and ignored (see sys/socket.h).

#define TCP_NODELAY 1
#define TCP_MAXSEG 2
#define TCP_KEEPIDLE 4
#define TCP_KEEPINTVL 5
#define TCP_KEEPCNT 6

__KOS_END_C
#endif //C_NETINET_TCP_H
