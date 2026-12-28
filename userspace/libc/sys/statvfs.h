#ifndef C_SYS_STATVFS_H
#define C_SYS_STATVFS_H

#include "../__kos_c.h"
__KOS_BEGIN_C

// A filesystem's size and free space (file.c). KOS doesn't report them
// yet: statvfs fails with ENOENT if path doesn't exist, and ENOTSUP if it
// does; fstatvfs with ENOTSUP.

typedef unsigned long fsblkcnt_t;
typedef unsigned long fsfilcnt_t;

struct statvfs {
    unsigned long f_bsize;    // block size
    unsigned long f_frsize;   // fragment size (what f_blocks counts)
    fsblkcnt_t f_blocks;      // size, in f_frsize units
    fsblkcnt_t f_bfree;       // free
    fsblkcnt_t f_bavail;      // free for anyone but root
    fsfilcnt_t f_files;
    fsfilcnt_t f_ffree;
    fsfilcnt_t f_favail;
    unsigned long f_fsid;
    unsigned long f_flag;
    unsigned long f_namemax;
};

#define ST_RDONLY 1
#define ST_NOSUID 2

int statvfs(const char* path, struct statvfs* st) __KOS_NOTHROW;
int fstatvfs(int fd, struct statvfs* st) __KOS_NOTHROW;

__KOS_END_C
#endif // C_SYS_STATVFS_H
