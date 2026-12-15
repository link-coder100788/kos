#ifndef KOS_V_SYS_IOCTL_H
#define KOS_V_SYS_IOCTL_H

// Empty: V's os module includes it, but a program only needs what
// it declares if it calls the parts of os that use it, which KOS can't do
// yet (terminal modes, window size, mapping memory). V declares the
// functions itself, so calling one fails at link time.

#endif
