// The *at functions: a relative path from a folder descriptor. KOS has
// no open folders yet, so a dirfd is AT_FDCWD (the current folder), or a
// descriptor whose path the kernel knows (fd syscall 31: a file's), whose
// folder... is that path itself, as for a folder opened with O_PATH.

#include "fcntl.h"
#include "stdio.h"
#include "unistd.h"
#include "sys/stat.h"
#include "errno.h"
#include "string.h"
#include "stdarg.h"
#include "syscall.h"

// The path to use for (dirfd, path) into buf: path itself if it's absolute
// or dirfd is AT_FDCWD, else dirfd's path joined to it. NULL (errno set)
// if dirfd isn't one.
static const char* at_path(int dirfd, const char* path, char* buf, size_t size) {
    if (!path) {
        errno = EFAULT;
        return NULL;
    }
    if (path[0] == '/' || dirfd == AT_FDCWD) return path;
    long n = (long)KOS_SVC(0x11, 31, dirfd, buf, size - 1, 0, 0);
    if (n < 0) {
        errno = EBADF;
        return NULL;
    }
    if ((size_t)n + 1 + strlen(path) + 1 > size) {
        errno = ENAMETOOLONG;
        return NULL;
    }
    buf[n] = '/';
    strcpy(buf + n + 1, path);
    return buf;
}

#define AT(dirfd, path) \
    char at_buf[512]; \
    const char* p = at_path((dirfd), (path), at_buf, sizeof at_buf); \
    if (!p) return -1

int openat(int dirfd, const char* path, int flags, ...) {
    va_list ap;
    va_start(ap, flags);
    int mode = va_arg(ap, int);
    va_end(ap);
    AT(dirfd, path);
    return open(p, flags, mode);
}

int fstatat(int dirfd, const char* path, struct stat* st, int flags) {
    (void)flags;
    if (path && !*path && dirfd != AT_FDCWD) return fstat(dirfd, st);
    AT(dirfd, path);
    return stat(p, st);
}

int mkdirat(int dirfd, const char* path, mode_t mode) {
    AT(dirfd, path);
    return mkdir(p, mode);
}

int fchmodat(int dirfd, const char* path, mode_t mode, int flags) {
    (void)flags;
    AT(dirfd, path);
    return chmod(p, mode);
}

int unlinkat(int dirfd, const char* path, int flags) {
    AT(dirfd, path);
    return flags & AT_REMOVEDIR ? rmdir(p) : unlink(p);
}

int renameat(int fromfd, const char* from, int tofd, const char* to) {
    char buf2[512];
    AT(fromfd, from);
    const char* q = at_path(tofd, to, buf2, sizeof buf2);
    if (!q) return -1;
    return rename(p, q);
}

ssize_t readlinkat(int dirfd, const char* path, char* buf, size_t size) {
    AT(dirfd, path);
    return readlink(p, buf, size);
}

int fchownat(int dirfd, const char* path, uid_t owner, gid_t group, int flags) {
    (void)flags;
    AT(dirfd, path);
    return chown(p, owner, group);
}

int faccessat(int dirfd, const char* path, int mode, int flags) {
    (void)flags;
    AT(dirfd, path);
    return access(p, mode);
}

int utimensat(int dirfd, const char* path, const struct timespec times[2], int flags) {
    (void)times, (void)flags;
    AT(dirfd, path);
    struct stat st;
    if (stat(p, &st) < 0) return -1;
    errno = ENOTSUP;
    return -1;
}

int futimens(int fd, const struct timespec times[2]) {
    (void)fd, (void)times;
    errno = ENOTSUP;
    return -1;
}

int mknod(const char* path, mode_t mode, dev_t dev) {
    (void)path, (void)mode, (void)dev;
    errno = ENOTSUP;
    return -1;
}

int mknodat(int dirfd, const char* path, mode_t mode, dev_t dev) {
    (void)dirfd, (void)path, (void)mode, (void)dev;
    errno = ENOTSUP;
    return -1;
}

// The large-file names glibc and musl also have (KOS's off_t is always 64
// bits), which programs look up with dlsym: OpenJDK's file system does.
int fstatat64(int dirfd, const char* path, struct stat* st, int flags) {
    return fstatat(dirfd, path, st, flags);
}

int openat64(int dirfd, const char* path, int flags, ...) {
    va_list ap;
    va_start(ap, flags);
    int mode = va_arg(ap, int);
    va_end(ap);
    return openat(dirfd, path, flags, mode);
}

// asmjit (Erlang's JIT) calls these by their large-file names.
int open64(const char* path, int flags, ...) {
    va_list ap;
    va_start(ap, flags);
    int mode = va_arg(ap, int);
    va_end(ap);
    return open(path, flags, mode);
}

int ftruncate64(int fd, off_t length) {
    return ftruncate(fd, length);
}
