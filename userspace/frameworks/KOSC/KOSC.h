#ifndef KOSC_H
#define KOSC_H

// Every header of the KOS C library, for module.modulemap. A new libc
// header goes here too, or Swift won't see it. (print/print.h is left out:
// it only forwards to stdio.h.)

#include "../../libc/sys.h"
#include "../../libc/syscall.h"
#include "../../libc/errno.h"

#include "../../libc/stdint.h"
#include "../../libc/inttypes.h"
#include "../../libc/limits.h"
#include "../../libc/sys/types.h"

#include "../../libc/stdlib.h"
#include "../../libc/string.h"
#include "../../libc/ctype.h"
#include "../../libc/stdio.h"
#include "../../libc/math.h"
#include "../../libc/locale.h"
#include "../../libc/assert.h"
#include "../../libc/setjmp.h"
#include "../../libc/signal.h"

#include "../../libc/unistd.h"
#include "../../libc/fcntl.h"
#include "../../libc/dirent.h"
#include "../../libc/sys/stat.h"
#include "../../libc/time.h"
#include "../../libc/sys/time.h"
#include "../../libc/sys/wait.h"
#include "../../libc/spawn.h"
#include "../../libc/sys/mman.h"
#include "../../libc/poll.h"
#include "../../libc/sys/select.h"
#include "../../libc/sys/uio.h"
#include "../../libc/sys/socket.h"
#include "../../libc/sys/un.h"
#include "../../libc/netinet/in.h"
#include "../../libc/netinet/tcp.h"
#include "../../libc/arpa/inet.h"
#include "../../libc/netdb.h"
#include "../../libc/termios.h"
#include "../../libc/regex.h"
#include "../../libc/wctype.h"
#include "../../libc/sys/ioctl.h"
#include "../../libc/sys/resource.h"
#include "../../libc/sys/times.h"
#include "../../libc/sys/utsname.h"
#include "../../libc/sys/param.h"
#include "../../libc/pwd.h"
#include "../../libc/grp.h"
#include "../../libc/langinfo.h"
#include "../../libc/dlfcn.h"
#include "../../libc/sched.h"
#include "../../libc/pthread.h"
#include "../../libc/semaphore.h"

#include "../../libc/net.h"
#include "../../libc/crypto.h"

#include "../../libc/canvas.h"
#include "../../libc/render3d.h"
#include "../../libc/gl.h"

// ---- for Swift --------------------------------------------------------
// Swift can't call C functions that take `...`, so these give it the
// ones it needs with fixed arguments.

// open() without the (ignored) mode argument.
static inline int kosc_open(const char* path, int flags) { return open(path, flags, 0); }

// stat(), which Swift can't name: `stat` there is the struct.
static inline int kosc_stat(const char* path, struct stat* st) { return stat(path, st); }

#endif // KOSC_H
