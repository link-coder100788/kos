// Included first in every V program's C (clang -include): what V's C
// expects of a Linux libc that KOS's libc doesn't have, or has elsewhere.
// (Threads, thread-locals, poll, mmap and termios are the libc's own.)
#ifndef KOS_V_H
#define KOS_V_H

// V calls this for thread ids, which on Linux is a syscall: the kernel's
// id for the calling thread.
unsigned v3_gettid(void);

#endif
