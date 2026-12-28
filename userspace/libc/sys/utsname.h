#ifndef C_SYS_UTSNAME_H
#define C_SYS_UTSNAME_H

#include "../__kos_c.h"
__KOS_BEGIN_C

// uname: sysname "KOS", nodename the system.hostname setting, release
// "0.1.0", version "KOS Kernel 0.1.0" and machine "aarch64" (sys.h's
// uname and utsname_t are the same).

#define UTS_LEN 65

#ifndef C_UTSNAME_DEFINED
#define C_UTSNAME_DEFINED
struct utsname {
    char sysname[UTS_LEN];
    char nodename[UTS_LEN];
    char release[UTS_LEN];
    char version[UTS_LEN];
    char machine[UTS_LEN];
};
#endif

// 0, or -1 for a bad buffer.
int uname(struct utsname* buf) __KOS_NOTHROW;

__KOS_END_C
#endif //C_SYS_UTSNAME_H
