#ifndef C_SYS_IOCTL_H
#define C_SYS_IOCTL_H

// ioctl (posix.c): only what programs most often ask.
//   TIOCGWINSZ  the console's size (80 x 25); ENOTTY for anything else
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
#define TIOCGWINSZ 0x5413
#define TIOCSWINSZ 0x5414
#define FIONREAD 0x541B
#define TIOCINQ FIONREAD
#define FIONBIO 0x5421
#define FIOCLEX 0x5451
#define FIONCLEX 0x5450

int ioctl(int fd, unsigned long request, ...);

#endif //C_SYS_IOCTL_H
