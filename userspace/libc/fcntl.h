#ifndef C_FCNTL_H
#define C_FCNTL_H

#include "__kos_c.h"
__KOS_BEGIN_C
__KOS_END_C
#include "sys/types.h"
__KOS_BEGIN_C

// open(). KOS reads and writes whole files, so an open file is a copy in
// memory: opening reads it all, and it's written back once its last
// descriptor is closed, or the program ends.

#define O_RDONLY 0
#define O_WRONLY 1
#define O_RDWR 2
#define O_ACCMODE 3
#define O_CREAT 0100
#define O_EXCL 0200
#define O_TRUNC 01000
#define O_APPEND 02000
// O_NONBLOCK makes reads and writes that would wait fail with EAGAIN (see
// F_SETFL). The rest are accepted and ignored: KOS has no controlling
// terminals, or exec to close descriptors on.
#define O_NOCTTY 0400
#define O_NONBLOCK 04000
#define O_NDELAY O_NONBLOCK
#define O_SYNC 04010000
#define O_DIRECTORY 0200000
#define O_NOFOLLOW 0400000
#define O_CLOEXEC 02000000
// No text/binary difference on KOS.
#define O_BINARY 0

// Opens `path` (relative to the current folder), returning the lowest
// free file descriptor, or -1 with errno: ENOENT (not there, without
// O_CREAT), EEXIST (there, with O_CREAT | O_EXCL), EISDIR, EACCES (not
// allowed), EMFILE (too many open). flags is one of O_RDONLY, O_WRONLY
// and O_RDWR, with any of O_CREAT, O_EXCL, O_TRUNC and O_APPEND (every
// write then goes at the end). A mode argument after O_CREAT is accepted
// and ignored: a new file gets KOS's usual permissions (see sys/stat.h).
int open(const char* path, int flags, ...) __KOS_NOTHROW;
// open(path, O_WRONLY | O_CREAT | O_TRUNC); the mode is ignored.
int creat(const char* path, int mode) __KOS_NOTHROW;
// The large-file name (off_t is always 64 bits), as glibc has it with
// _LARGEFILE64_SOURCE: the same as open.
int open64(const char* path, int flags, ...) __KOS_NOTHROW;

// fcntl() commands. F_DUPFD (and F_DUPFD_CLOEXEC) gives a copy of fd on
// the lowest free descriptor >= its int argument. F_GETFL gives O_RDWR
// (whatever fd was opened for), with O_NONBLOCK if it's set, and F_SETFL
// sets or clears O_NONBLOCK: then a read or write that would wait fails
// with EAGAIN instead. F_GETFD and F_SETFD get and set FD_CLOEXEC: exec
// closes such descriptors (O_CLOEXEC, pipe2's and SOCK_CLOEXEC set it).
#define F_DUPFD 0
#define F_GETFD 1
#define F_SETFD 2
#define F_GETFL 3
#define F_SETFL 4
// Record locks: KOS has no file locks yet, so F_SETLK and F_SETLKW always
// succeed (they keep nothing out) and F_GETLK finds nothing (F_UNLCK).
#define F_GETLK 5
#define F_SETLK 6
#define F_SETLKW 7
#define F_RDLCK 0
#define F_WRLCK 1
#define F_UNLCK 2
struct flock {
    short l_type;
    short l_whence;
    off_t l_start;
    off_t l_len;
    pid_t l_pid;
};
#define F_DUPFD_CLOEXEC 1030
#define FD_CLOEXEC 1

// Returns what the command gives (0 for the setters), or -1 with errno
// (EBADF for a closed fd, EINVAL for another command, EMFILE).
int fcntl(int fd, int cmd, ...) __KOS_NOTHROW;

// Makes sure offset..offset+len of fd's file is there, growing the file
// with zeros if need be (linux.c). 0, or an error number.
int posix_fallocate(int fd, off_t offset, off_t len) __KOS_NOTHROW;

// Advice on how a file will be read: KOS takes none (linux.c: 0).
#define POSIX_FADV_NORMAL 0
#define POSIX_FADV_RANDOM 1
#define POSIX_FADV_SEQUENTIAL 2
#define POSIX_FADV_WILLNEED 3
#define POSIX_FADV_DONTNEED 4
#define POSIX_FADV_NOREUSE 5
int posix_fadvise(int fd, off_t offset, off_t len, int advice) __KOS_NOTHROW;

// The *at functions (at.c): a relative path is taken from folder fd
// dirfd (AT_FDCWD: the current folder) instead of the current folder. A
// dirfd must be one whose path the kernel knows (a file's): KOS has no
// open folders yet, so it's usually AT_FDCWD.
#define AT_FDCWD -100
#define AT_SYMLINK_NOFOLLOW 0x100
#define AT_REMOVEDIR 0x200
#define AT_SYMLINK_FOLLOW 0x400
#define AT_EACCESS 0x200
int openat(int dirfd, const char* path, int flags, ...) __KOS_NOTHROW;

__KOS_END_C
#endif //C_FCNTL_H
