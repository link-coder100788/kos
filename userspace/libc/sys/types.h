#ifndef C_SYS_TYPES_H
#define C_SYS_TYPES_H

#include "../__kos_c.h"
__KOS_BEGIN_C

// POSIX's types for sizes, offsets and ids.

__KOS_END_C
#include <stddef.h>
__KOS_BEGIN_C

#ifndef C_TIME_T
#define C_TIME_T
typedef long time_t;
#endif

typedef long ssize_t;         // a size, or -1 for an error
typedef long off_t;           // a position in a file
typedef long loff_t;          // (Linux's name for it)
typedef char* caddr_t;        // an address, as BSD's old interfaces take it
typedef unsigned int mode_t;  // a file's kind and permission bits (sys/stat.h)
typedef unsigned long dev_t;  // a device (always 0 on KOS)
typedef unsigned long ino_t;  // a file's number (on KOS, a hash of its absolute path)
typedef unsigned long nlink_t;
typedef long blksize_t;
typedef long blkcnt_t;
typedef int pid_t;            // a process (task) id
typedef unsigned int uid_t;   // a user id: root is 0, others 1000 and up
typedef unsigned int gid_t;   // a group id (KOS has no groups)
typedef unsigned int id_t;    // a pid, uid or gid
typedef unsigned int useconds_t;
typedef long suseconds_t;
// The old BSD short names.
typedef unsigned char u_char;
typedef unsigned short u_short;
typedef unsigned int u_int;
typedef unsigned long u_long;

__KOS_END_C
#endif //C_SYS_TYPES_H
