#ifndef C_SYS_STAT_H
#define C_SYS_STAT_H

#include "../__kos_c.h"
__KOS_BEGIN_C

// What a file is: stat(), fstat(), and mkdir() and chmod() with modes.
//
// KOS's permissions are simpler than Unix's (see `chmod` in the README): an
// owner, who may always read and write, and whether everyone else may
// read and write. There are no groups and no execute bit (anything that
// can be read can be run), so st_mode has the owner's rwx, and r-x / -w-
// for group and others alike from the two flags. KOS doesn't keep file
// times yet, so the st_*time fields are 0. Its disk has no inode numbers
// either: st_ino is a hash of the file's absolute path (KOS has no hard
// links, so that's the file), on st_dev 1, so two paths are the same file
// exactly when their st_dev and st_ino are.

__KOS_END_C
#include "types.h"
__KOS_BEGIN_C

#ifndef C_TIMESPEC
#define C_TIMESPEC
struct timespec {
    time_t tv_sec;
    long tv_nsec;
};
#endif

struct stat {
    dev_t st_dev;
    ino_t st_ino;
    mode_t st_mode;
    nlink_t st_nlink;
    uid_t st_uid;
    gid_t st_gid;
    dev_t st_rdev;
    off_t st_size;
    blksize_t st_blksize;
    blkcnt_t st_blocks;
    struct timespec st_atim;
    struct timespec st_mtim;
    struct timespec st_ctim;
};
#define st_atime st_atim.tv_sec
#define st_mtime st_mtim.tv_sec
#define st_ctime st_ctim.tv_sec

#define S_IFMT 0170000
#define S_IFIFO 0010000
#define S_IFCHR 0020000
#define S_IFDIR 0040000
#define S_IFBLK 0060000
#define S_IFREG 0100000
#define S_IFLNK 0120000
#define S_IFSOCK 0140000

#define S_ISFIFO(m) (((m) & S_IFMT) == S_IFIFO)
#define S_ISCHR(m) (((m) & S_IFMT) == S_IFCHR)
#define S_ISDIR(m) (((m) & S_IFMT) == S_IFDIR)
#define S_ISBLK(m) (((m) & S_IFMT) == S_IFBLK)
#define S_ISREG(m) (((m) & S_IFMT) == S_IFREG)
#define S_ISLNK(m) (((m) & S_IFMT) == S_IFLNK)
#define S_ISSOCK(m) (((m) & S_IFMT) == S_IFSOCK)

#define S_IRWXU 0700
#define S_IRUSR 0400
#define S_IWUSR 0200
// Their old names.
#define S_IREAD S_IRUSR
#define S_IWRITE S_IWUSR
#define S_IEXEC S_IXUSR
#define S_IXUSR 0100
#define S_IRWXG 0070
#define S_IRGRP 0040
#define S_IWGRP 0020
#define S_IXGRP 0010
#define S_IRWXO 0007
#define S_IROTH 0004
#define S_IWOTH 0002
#define S_IXOTH 0001
#define S_ISUID 04000
#define S_ISGID 02000
#define S_ISVTX 01000

// Fills *st for path: st_mode (S_IFREG or S_IFDIR, and the permission
// bits above), st_uid (the owner), st_size, st_blocks (512-byte blocks)
// and st_nlink (1); the rest are 0. 0, or -1 with errno set (ENOENT...).
// KOS has no links, so lstat is stat.
int stat(const char* path, struct stat* st) __KOS_NOTHROW;
int lstat(const char* path, struct stat* st) __KOS_NOTHROW;
// stat for an open descriptor: a file's size is what it is now, with
// this program's unsaved writes. The console and /dev/null-like
// descriptors are S_IFCHR, pipes S_IFIFO; st_uid is whoever opened it.
int fstat(int fd, struct stat* st) __KOS_NOTHROW;
// chmod of an open file.
int fchmod(int fd, mode_t mode) __KOS_NOTHROW;
// The *at forms (at.c; see fcntl.h's AT_FDCWD).
int fstatat(int dirfd, const char* path, struct stat* st, int flags) __KOS_NOTHROW;
int mkdirat(int dirfd, const char* path, mode_t mode) __KOS_NOTHROW;
int fchmodat(int dirfd, const char* path, mode_t mode, int flags) __KOS_NOTHROW;
// Setting a file's times: KOS's files keep their own (see utime.h), so
// these fail with ENOTSUP (ENOENT if there's no such file).
#define UTIME_NOW ((1L << 30) - 1L)
#define UTIME_OMIT ((1L << 30) - 2L)
int utimensat(int dirfd, const char* path, const struct timespec times[2], int flags) __KOS_NOTHROW;
int futimens(int fd, const struct timespec times[2]) __KOS_NOTHROW;
// Device and FIFO files: KOS has neither (ENOTSUP).
int mknod(const char* path, mode_t mode, dev_t dev) __KOS_NOTHROW;
int mknodat(int dirfd, const char* path, mode_t mode, dev_t dev) __KOS_NOTHROW;
// Makes a folder. 0, or -1 (EEXIST if something's there, ENOENT if its
// parent isn't). The mode is ignored: a new folder gets KOS's usual
// permissions.
int mkdir(const char* path, mode_t mode) __KOS_NOTHROW;
// Others may read if the mode has S_IROTH or S_IRGRP, and write if it has
// S_IWOTH or S_IWGRP; the owner's bits can't be taken away. Only the
// owner (or root) may. 0, or -1 with errno set (EACCES, ENOENT).
int chmod(const char* path, mode_t mode) __KOS_NOTHROW;
// KOS has no umask: returns 022 and changes nothing.
mode_t umask(mode_t mask) __KOS_NOTHROW;
// KOS has pipes (unistd.h's pipe) but not named ones in the file system:
// mkfifo fails with ENOTSUP.
int mkfifo(const char* path, mode_t mode) __KOS_NOTHROW;

__KOS_END_C
#endif //C_SYS_STAT_H
