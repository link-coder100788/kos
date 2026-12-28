#ifndef C_MNTENT_H
#define C_MNTENT_H

#include "__kos_c.h"
__KOS_BEGIN_C

// The mounted filesystems (linux.c): KOS has one, its disk, but no
// /proc/mounts to read them from, so setmntent fails (ENOENT).

__KOS_END_C
#include "stdio.h"
__KOS_BEGIN_C

#define MOUNTED "/etc/mtab"
struct mntent {
    char* mnt_fsname;
    char* mnt_dir;
    char* mnt_type;
    char* mnt_opts;
    int mnt_freq;
    int mnt_passno;
};

FILE* setmntent(const char* path, const char* mode) __KOS_NOTHROW;
struct mntent* getmntent(FILE* f) __KOS_NOTHROW;
struct mntent* getmntent_r(FILE* f, struct mntent* m, char* buf, int size) __KOS_NOTHROW;
int endmntent(FILE* f) __KOS_NOTHROW;
char* hasmntopt(const struct mntent* m, const char* opt) __KOS_NOTHROW;

__KOS_END_C
#endif // C_MNTENT_H
