// What V's generated C calls that KOS's libc doesn't have (see
// include/kos_v.h). Linked into every V program.
#include "kos_v.h"
#include "unistd.h"
#include "poll.h"

unsigned v3_gettid(void) {
    return (unsigned)getpid();
}

int poll(struct pollfd* fds, nfds_t n, int timeout_ms) {
    (void)timeout_ms;
    for (nfds_t i = 0; i < n; i++)
        fds[i].revents = fds[i].fd < 0 ? 0 : fds[i].events & (POLLIN | POLLOUT);
    return (int)n;
}
