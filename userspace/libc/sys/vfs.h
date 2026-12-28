#ifndef C_SYS_VFS_H
#define C_SYS_VFS_H

#include "../__kos_c.h"
__KOS_BEGIN_C

// Linux's statfs (file.c): a filesystem's type and size. KOS doesn't report
// them yet: statfs fails with ENOENT if path doesn't exist and ENOTSUP if it
// does; fstatfs with ENOTSUP. (statvfs, in sys/statvfs.h, is POSIX's.)

__KOS_END_C
#include "types.h"
__KOS_BEGIN_C

typedef struct { int __val[2]; } fsid_t;

struct statfs {
    long f_type;
    long f_bsize;
    unsigned long f_blocks;
    unsigned long f_bfree;
    unsigned long f_bavail;
    unsigned long f_files;
    unsigned long f_ffree;
    fsid_t f_fsid;
    long f_namelen;
    long f_frsize;
    long f_flags;
    long f_spare[4];
};

int statfs(const char* path, struct statfs* st) __KOS_NOTHROW;
int fstatfs(int fd, struct statfs* st) __KOS_NOTHROW;

__KOS_END_C
#endif // C_SYS_VFS_H
