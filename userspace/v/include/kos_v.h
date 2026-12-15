// Included first in every V program's C (clang -include): what V's C
// expects of a Linux libc that KOS's libc doesn't have, or has elsewhere.
#ifndef KOS_V_H
#define KOS_V_H

// KOS doesn't set up thread-local storage (TPIDR_EL0 is 0), and a program
// has one thread, so V's thread-locals are plain globals.
#define V_THREAD_LOCAL
#define _Thread_local

// V calls this for thread ids, which on Linux is a syscall. One thread:
// the process id.
unsigned v3_gettid(void);

#endif
