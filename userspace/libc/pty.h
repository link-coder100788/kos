#ifndef C_PTY_H
#define C_PTY_H

// Pseudo-terminals (posix.c; the kernel's pty.rs): a master end that
// "types" into a slave end, which acts as a terminal for whatever has it
// as its stdin, stdout and stderr.
//   openpty    a new pair; name (if not NULL, 32 bytes) gets "/dev/pts/N",
//              and t and w (if not NULL) are its settings and size
//   login_tty  in a child: a new session with fd as its controlling
//              terminal and as its 0, 1 and 2
//   forkpty    openpty, fork and login_tty: 0 in the child; the child's
//              pid and the master in the parent

#include "termios.h"
#include "sys/ioctl.h"
#include "sys/types.h"

int openpty(int* master, int* slave, char* name, const struct termios* t, const struct winsize* w);
int login_tty(int fd);
pid_t forkpty(int* master, char* name, const struct termios* t, const struct winsize* w);

#endif //C_PTY_H
