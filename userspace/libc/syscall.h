#ifndef C_SYSCALL_H
#define C_SYSCALL_H

#include "__kos_c.h"
__KOS_BEGIN_C

// The one way into the kernel (syscall.s): every syscall wrapper in this
// library calls kos_syscall, since tcc can't compile inline asm that does
// `svc`. Syscall `nr` gets a0..a4 in x0..x4 and the sub-command in x16;
// the result is what it leaves in x0. An `nr` it doesn't know returns -1.

__KOS_END_C
#include <stdint.h>
__KOS_BEGIN_C

// Makes syscall nr (sub-command sub) with arguments a0-a4, and returns x0:
// -1 (UINT64_MAX) for failure, when last_error() (sys.h) says why. Use
// the wrappers in sys.h and the rest; this is for syscalls they don't
// cover. The README's "Syscalls" table lists every one.
uint64_t kos_syscall(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4,
                     uint64_t sub, uint64_t nr) __KOS_NOTHROW;

// kos_syscall with the syscall number and sub-command first, and the
// arguments cast to what it takes.
#define KOS_SVC(nr, sub, a0, a1, a2, a3, a4) \
    kos_syscall((uint64_t)(a0), (uint64_t)(a1), (uint64_t)(a2), (uint64_t)(a3), (uint64_t)(a4), (uint64_t)(sub), (nr))

__KOS_END_C
// Also <syscall.h> on Linux: syscall() and the SYS_ numbers.
#include "sys/syscall.h"

#endif //C_SYSCALL_H
