#ifndef C_SYS_IOCTL_H
#define C_SYS_IOCTL_H

#include "../__kos_c.h"
__KOS_BEGIN_C

// ioctl (posix.c): only what programs most often ask.
//   TIOCGWINSZ / TIOCSWINSZ  a terminal's size (the console's is 80 x 25)
//   TIOCSCTTY   make a pty the calling session leader's controlling terminal
//   TIOCGPGRP / TIOCSPGRP    tcgetpgrp / tcsetpgrp
//   FIONBIO     *(int*) arg != 0 makes fd non-blocking (as O_NONBLOCK)
//   FIONREAD    how much could be read now: 0 (KOS can't say); 1 for a file
// Anything else fails with ENOTTY (or EINVAL).

struct winsize {
    unsigned short ws_row;
    unsigned short ws_col;
    unsigned short ws_xpixel;
    unsigned short ws_ypixel;
};

#define TCGETS 0x5401
#define TCSETS 0x5402
#define TIOCSCTTY 0x540E
#define TIOCGPGRP 0x540F
#define TIOCSPGRP 0x5410
#define TIOCGWINSZ 0x5413
#define TIOCSWINSZ 0x5414
#define FIONREAD 0x541B
#define TIOCINQ FIONREAD
#define FIONBIO 0x5421
#define TIOCNOTTY 0x5422
#define FIOCLEX 0x5451
#define FIONCLEX 0x5450

int ioctl(int fd, unsigned long request, ...) __KOS_NOTHROW;

__KOS_END_C
#endif //C_SYS_IOCTL_H
