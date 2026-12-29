// File descriptors and FILE streams (fcntl.h, unistd.h, stdio.h) over
// the kernel's file descriptors (sys.h's fd_*): files, pipes and the
// console. The kernel keeps an open file in memory and writes it back when
// its last descriptor is closed. Descriptors 0-2 are stdin, stdout and
// stderr, as whoever started the program set them up. Then the rest of
// POSIX's files: sys/stat.h, dirent.h, rename().

#include "stdio.h"
#include "stdlib.h"
#include "string.h"
#include "sys.h"
#include "syscall.h"

#define KFAIL ((uint64_t)-1)
#include "errno.h"
#include "fcntl.h"
#include "unistd.h"
#include "sys/stat.h"
#include "sys/statvfs.h"
#include "sys/vfs.h"
#include "sys/time.h"
#include "dirent.h"
#include "utime.h"
#include <stdarg.h>

// ---- file descriptors ---------------------------------------------------------

// Sets errno from why the kernel said the last call failed (FsError's
// and fd.rs's words), and returns -1.
int __kos_failed(void) {
    const char* why = last_error();
    if (strstr(why, "no such file")) errno = ENOENT;
    else if (strstr(why, "timed out")) errno = ETIMEDOUT;
    else if (strstr(why, "interrupted")) errno = EINTR;
    else if (strstr(why, "couldn't connect")) errno = ECONNREFUSED;
    else if (strstr(why, "couldn't find host") || strstr(why, "can't look up") || strstr(why, "has no address")) errno = EHOSTUNREACH;
    else if (strstr(why, "no network")) errno = ENETDOWN;
    else if (strstr(why, "is in use") || strstr(why, "DHCP's")) errno = EADDRINUSE;
    else if (strstr(why, "not a socket")) errno = ENOTSOCK;
    else if (strstr(why, "not connected")) errno = ENOTCONN;
    else if (strstr(why, "already connected")) errno = EISCONN;
    else if (strstr(why, "isn't listening") || strstr(why, "can't listen on that") || strstr(why, "already bound") || strstr(why, "is listening")) errno = EINVAL;
    else if (strstr(why, "closed the connection") || strstr(why, "socket closed") || strstr(why, "listener closed")) errno = ECONNRESET;
    else if (strstr(why, "datagram too big")) errno = EMSGSIZE;
    else if (strstr(why, "bad socket kind")) errno = EPROTONOSUPPORT;
    else if (strstr(why, "no such program") || strstr(why, "no such task")) errno = ESRCH;
    else if (strstr(why, "another user")) errno = EPERM;
    else if (strstr(why, "out of address space") || strstr(why, "out of memory") || strstr(why, "not all mapped")) errno = ENOMEM;
    else if (strstr(why, "bad signal") || strstr(why, "bad how") || strstr(why, "address out of range") || strstr(why, "bad address")
             || strstr(why, "length is 0") || strstr(why, "bad port") || strstr(why, "bad poll array")) errno = EINVAL;
    else if (strstr(why, "only files can be truncated")) errno = EINVAL;
    else if (strstr(why, "already exists")) errno = EEXIST;
    else if (strstr(why, "too many open files")) errno = EMFILE;
    else if (strstr(why, "bad file descriptor") || strstr(why, "not open for")) errno = EBADF;
    else if (strstr(why, "is a folder")) errno = EISDIR;
    else if (strstr(why, "not a folder")) errno = ENOTDIR;
    else if (strstr(why, "isn't empty")) errno = ENOTEMPTY;
    else if (strstr(why, "disk is full")) errno = ENOSPC;
    else if (strstr(why, "permission denied")) errno = EACCES;
    else if (strstr(why, "bad path") || strstr(why, "bad whence") || strstr(why, "bad offset")) errno = EINVAL;
    else if (strstr(why, "bad buffer")) errno = EFAULT;
    else if (strstr(why, "only files can seek")) errno = ESPIPE;
    else if (strstr(why, "nothing reads from that pipe")) errno = EPIPE;
    else if (strstr(why, "not a terminal") || strstr(why, "not a pseudo-terminal")) errno = ENOTTY;
    else if (strstr(why, "not permitted")) errno = EPERM;
    else if (strstr(why, "hung up")) errno = EIO;
    else errno = EIO;
    return -1;
}

#define failed __kos_failed

// O_NONBLOCK, by descriptor (the kernel's reads and writes take "don't
// wait" each time). Closing a descriptor forgets it; dup2 copies it.
static unsigned char nonblocking[256];

int __kos_nonblocking(int fd) {
    return fd >= 0 && fd < 256 && nonblocking[fd];
}

void __kos_set_nonblocking(int fd, int on) {
    if (fd >= 0 && fd < 256) nonblocking[fd] = on != 0;
}

// FD_CLOEXEC is the kernel's: exec closes those descriptors.
int __kos_set_cloexec(int fd, int on) {
    return KOS_SVC(0x11, 24, fd, on != 0, 0, 0, 0) == KFAIL ? failed() : 0;
}

int open(const char* path, int flags, ...) {
    long fd = fd_open(path, flags & ~(O_NONBLOCK | O_CLOEXEC | O_NOCTTY));
    if (fd < 0) return failed();
    __kos_set_nonblocking((int)fd, flags & O_NONBLOCK);
    if (flags & O_CLOEXEC) __kos_set_cloexec((int)fd, 1);
    return (int)fd;
}

ssize_t read(int fd, void* buf, size_t n) {
    long got = __kos_nonblocking(fd) ? fd_read_now(fd, buf, n) : fd_read(fd, buf, n);
    if (got == -2) {
        errno = EAGAIN;
        return -1;
    }
    return got < 0 ? failed() : (ssize_t)got;
}

ssize_t write(int fd, const void* buf, size_t n) {
    long done = __kos_nonblocking(fd) ? fd_write_now(fd, buf, n) : fd_write(fd, buf, n);
    if (done == -2) {
        errno = EAGAIN;
        return -1;
    }
    return done < 0 ? failed() : (ssize_t)done;
}

int creat(const char* path, int mode) {
    (void)mode;
    return open(path, O_WRONLY | O_CREAT | O_TRUNC);
}

int fcntl(int fd, int cmd, ...) {
    kos_stat_t st;
    if (fd_stat(fd, &st) < 0) return failed();
    switch (cmd) {
        case F_DUPFD:
        case F_DUPFD_CLOEXEC: {
            va_list args;
            va_start(args, cmd);
            int from = va_arg(args, int);
            va_end(args);
            // The first descriptor from `from` up that isn't open.
            for (int to = from < 0 ? 0 : from; to < 256; to++) {
                if (fd_stat(to, &st) < 0) {
                    int r = dup2(fd, to);
                    if (r >= 0 && cmd == F_DUPFD_CLOEXEC) __kos_set_cloexec(r, 1);
                    return r;
                }
            }
            errno = EMFILE;
            return -1;
        }
        case F_GETFD: {
            uint64_t r = KOS_SVC(0x11, 25, fd, 0, 0, 0, 0);
            return r == KFAIL ? failed() : (r ? FD_CLOEXEC : 0);
        }
        case F_GETFL: return O_RDWR | (__kos_nonblocking(fd) ? O_NONBLOCK : 0);
        case F_SETFL: {
            va_list args;
            va_start(args, cmd);
            int flags = va_arg(args, int);
            va_end(args);
            __kos_set_nonblocking(fd, flags & O_NONBLOCK);
            return 0;
        }
        case F_SETFD: {
            va_list args;
            va_start(args, cmd);
            int flags = va_arg(args, int);
            va_end(args);
            return __kos_set_cloexec(fd, flags & FD_CLOEXEC);
        }
        case F_SETLK:
        case F_SETLKW:
            return 0;
        case F_GETLK: {
            va_list args;
            va_start(args, cmd);
            struct flock* l = va_arg(args, struct flock*);
            va_end(args);
            l->l_type = F_UNLCK;
            return 0;
        }
        default: errno = EINVAL; return -1;
    }
}

off_t lseek(int fd, off_t offset, int whence) {
    long pos = fd_seek(fd, offset, whence);
    return pos < 0 ? failed() : (off_t)pos;
}

int close(int fd) {
    __kos_set_nonblocking(fd, 0);
    return fd_close(fd) < 0 ? failed() : 0;
}

int dup(int fd) {
    long n = fd_dup(fd);
    return n < 0 ? failed() : (int)n;
}

int dup2(int fd, int to) {
    long n = fd_dup2(fd, to);
    if (n < 0) return failed();
    __kos_set_nonblocking(to, __kos_nonblocking(fd));
    return (int)n;
}

int pipe(int fds[2]) {
    return fd_pipe(fds) < 0 ? failed() : 0;
}

pid_t getpid(void) {
    return (pid_t)proc_self();
}

int isatty(int fd) {
    if (fd_isatty(fd)) return 1;
    errno = ENOTTY;
    return 0;
}

int unlink(const char* path) {
    kos_stat_t st;
    if (fs_stat(path, &st) < 0) return failed();
    if (st.kind == KOS_FOLDER) {
        errno = EISDIR;
        return -1;
    }
    return fs_remove(path) < 0 ? failed() : 0;
}

int rmdir(const char* path) {
    kos_stat_t st;
    if (fs_stat(path, &st) < 0) return failed();
    if (st.kind != KOS_FOLDER) {
        errno = ENOTDIR;
        return -1;
    }
    fs_entry_t* entries;
    int count;
    if ((entries = fs_list(path, &count)) != NULL) {
        free(entries);
        if (count > 0) {
            errno = ENOTEMPTY;
            return -1;
        }
    }
    return fs_remove(path) < 0 ? failed() : 0;
}

// A program may be named without its extension ("/bin/ls" for
// /bin/ls.elf.b64), as exec takes it: so a shell's PATH search finds it.
// For a path with no '.' in its last part that doesn't exist, stat and
// access look at the program it names, if there is one.
static const char* const program_exts[] = {".elf", ".elf.b64", ".kbin", ".beams"};

static long stat_or_program(const char* path, kos_stat_t* st) {
    if (fs_stat(path, st) == 0) return 0;
    const char* base = strrchr(path, '/');
    base = base ? base + 1 : path;
    size_t n = strlen(path);
    if (!*base || strchr(base, '.') || n + 9 > 512) return -1;
    char buf[512];
    for (size_t i = 0; i < sizeof program_exts / sizeof *program_exts; i++) {
        memcpy(buf, path, n);
        strcpy(buf + n, program_exts[i]);
        if (fs_stat(buf, st) == 0 && st->kind != KOS_FOLDER) return 0;
    }
    // Why the name itself wasn't found.
    return fs_stat(path, st);
}

int access(const char* path, int mode) {
    kos_stat_t st;
    if (stat_or_program(path, &st) < 0) return failed();
    long me = getuid();
    int mine = me == 0 || (long)st.owner == me;
    if (((mode & (R_OK | X_OK)) && !mine && !(st.flags & 1)) || ((mode & W_OK) && !mine && !(st.flags & 2))) {
        errno = EACCES;
        return -1;
    }
    return 0;
}

char* getcwd(char* buf, size_t size) {
    if (fs_cwd(buf, size) < 0) {
        errno = ERANGE;
        return NULL;
    }
    return buf;
}

int chdir(const char* path) {
    return fs_chdir(path) < 0 ? failed() : 0;
}

// ---- FILE streams -------------------------------------------------------------

struct FILE {
    int fd;
    int eof;
    int err;
    // What ungetc() put back, or EOF.
    int unget;
};

static FILE console[3] = { { 0, 0, 0, EOF }, { 1, 0, 0, EOF }, { 2, 0, 0, EOF } };
FILE* stdin = &console[0];
FILE* stdout = &console[1];
FILE* stderr = &console[2];

FILE* fdopen(int fd, const char* mode) {
    (void)mode;
    FILE* f = alloc_z(sizeof(FILE));
    if (!f) {
        errno = ENOMEM;
        return NULL;
    }
    f->fd = fd;
    f->unget = EOF;
    return f;
}

// open()'s flags for an fopen() mode, or -1.
static int mode_flags(const char* mode) {
    int plus = strchr(mode, '+') != NULL;
    switch (mode[0]) {
        case 'r': return plus ? O_RDWR : O_RDONLY;
        case 'w': return (plus ? O_RDWR : O_WRONLY) | O_CREAT | O_TRUNC;
        case 'a': return (plus ? O_RDWR : O_WRONLY) | O_CREAT | O_APPEND;
        default: errno = EINVAL; return -1;
    }
}

FILE* fopen(const char* path, const char* mode) {
    int flags = mode_flags(mode);
    if (flags < 0) return NULL;
    int fd = open(path, flags);
    if (fd < 0) return NULL;
    FILE* f = fdopen(fd, mode);
    if (!f) close(fd);
    return f;
}

int fclose(FILE* f) {
    int result = f >= console && f <= &console[2] ? 0 : close(f->fd);
    if (f < console || f > &console[2]) free(f);
    return result < 0 ? EOF : 0;
}

FILE* freopen(const char* path, const char* mode, FILE* f) {
    f->eof = f->err = 0;
    f->unget = EOF;
    if (!path) return f;
    int flags = mode_flags(mode);
    if (flags < 0) return NULL;
    int fd = open(path, flags);
    if (fd < 0) return NULL;
    // Into the descriptor f already had, so stdin stays 0.
    if (dup2(fd, f->fd) < 0) {
        close(fd);
        return NULL;
    }
    close(fd);
    return f;
}

char* tmpnam(char* buf) {
    static char name[L_tmpnam];
    static unsigned counter;
    if (!buf) buf = name;
    fs_mkdir("/tmp");
    struct stat st;
    do {
        snprintf(buf, L_tmpnam, "/tmp/t%lx%u", (unsigned long)(uptime_ms() & 0xffffff), counter++);
    } while (stat(buf, &st) == 0);
    return buf;
}

FILE* tmpfile(void) {
    char name[L_tmpnam];
    return fopen(tmpnam(name), "w+");
}

int setvbuf(FILE* f, char* buf, int mode, size_t size) {
    (void)f; (void)buf; (void)mode; (void)size;
    return 0;
}

void setbuf(FILE* f, char* buf) {
    (void)f; (void)buf;
}

int fflush(FILE* f) {
    (void)f;
    return 0;
}

size_t fread(void* buf, size_t size, size_t n, FILE* f) {
    size_t want = size * n;
    if (want == 0) return 0;
    size_t done = 0;
    if (f->unget != EOF) {
        *(unsigned char*)buf = (unsigned char)f->unget;
        f->unget = EOF;
        done = 1;
    }
    while (done < want) {
        ssize_t got = read(f->fd, (char*)buf + done, want - done);
        if (got < 0) {
            f->err = 1;
            break;
        }
        if (got == 0) {
            f->eof = 1;
            break;
        }
        done += (size_t)got;
    }
    return done / size;
}

size_t fwrite(const void* buf, size_t size, size_t n, FILE* f) {
    if (size * n == 0) return 0;
    if (write(f->fd, buf, size * n) < 0) {
        f->err = 1;
        return 0;
    }
    return n;
}

#undef getc
#undef putc
int getc(FILE* f) {
    return fgetc(f);
}

int putc(int c, FILE* f) {
    return fputc(c, f);
}

int fseeko(FILE* f, off_t offset, int whence) {
    return fseek(f, (long)offset, whence);
}

off_t ftello(FILE* f) {
    return (off_t)ftell(f);
}

int fgetc(FILE* f) {
    unsigned char c;
    return fread(&c, 1, 1, f) == 1 ? c : EOF;
}

int getchar(void) {
    return fgetc(stdin);
}

int ungetc(int c, FILE* f) {
    if (c == EOF || f->unget != EOF) return EOF;
    f->unget = (unsigned char)c;
    f->eof = 0;
    return f->unget;
}

char* fgets(char* buf, int size, FILE* f) {
    int n = 0;
    while (n < size - 1) {
        int c = fgetc(f);
        if (c == EOF) break;
        buf[n++] = (char)c;
        if (c == '\n') break;
    }
    if (n == 0) return NULL;
    buf[n] = '\0';
    return buf;
}

int fputc(int c, FILE* f) {
    unsigned char b = (unsigned char)c;
    return fwrite(&b, 1, 1, f) == 1 ? b : EOF;
}

int fputs(const char* s, FILE* f) {
    size_t len = strlen(s);
    return len == 0 || fwrite(s, len, 1, f) == 1 ? 0 : EOF;
}

int vfprintf(FILE* f, const char* format, va_list args) {
    if (f->fd == 1 || f->fd == 2) return vdprintf(f->fd, format, args);
    va_list again;
    va_copy(again, args);
    int n = vsnprintf(NULL, 0, format, args);
    char* text = alloc(n + 1);
    if (!text) {
        va_end(again);
        f->err = 1;
        return -1;
    }
    vsnprintf(text, n + 1, format, again);
    va_end(again);
    size_t written = n ? fwrite(text, n, 1, f) : 1;
    free(text);
    return written == 1 ? n : -1;
}

int fprintf(FILE* f, const char* format, ...) {
    va_list args;
    va_start(args, format);
    int n = vfprintf(f, format, args);
    va_end(args);
    return n;
}

int fseek(FILE* f, long offset, int whence) {
    // A put-back byte was one before the descriptor's position.
    if (whence == SEEK_CUR && f->unget != EOF) offset--;
    if (lseek(f->fd, offset, whence) < 0) return -1;
    f->eof = 0;
    f->unget = EOF;
    return 0;
}

long ftell(FILE* f) {
    long pos = lseek(f->fd, 0, SEEK_CUR);
    return pos < 0 || f->unget == EOF ? pos : pos - 1;
}

void rewind(FILE* f) {
    fseek(f, 0, SEEK_SET);
    f->err = 0;
}

int feof(FILE* f) { return f->eof; }
int ferror(FILE* f) { return f->err; }
void clearerr(FILE* f) { f->eof = f->err = 0; }

void perror(const char* s) {
    if (s && *s) fprintf(stderr, "%s: %s\n", s, strerror(errno));
    else fprintf(stderr, "%s\n", strerror(errno));
}
int fileno(FILE* f) { return f->fd; }

int remove(const char* path) {
    return fs_remove(path) < 0 ? failed() : 0;
}

int rename(const char* from, const char* to) {
    return fs_rename(from, to) < 0 ? failed() : 0;
}

// ---- sys/stat.h ---------------------------------------------------------------

// `path` made absolute (from the current folder) and tidied into out:
// no ".", "..", or doubled or trailing slashes. Returns its length, or -1
// if it won't fit.
long __kos_abs_path(const char* path, char* out, size_t size) {
    char joined[1024];
    if (path[0] == '/') {
        if (strlen(path) >= sizeof joined) return -1;
        strcpy(joined, path);
    } else {
        if (!getcwd(joined, sizeof joined)) return -1;
        size_t n = strlen(joined);
        if (n + 1 + strlen(path) >= sizeof joined) return -1;
        joined[n] = '/';
        strcpy(joined + n + 1, path);
    }
    // Copy it over a part at a time, dropping "." and backing up for "..".
    size_t len = 0;
    const char* p = joined;
    while (*p) {
        while (*p == '/') p++;
        const char* end = p;
        while (*end && *end != '/') end++;
        size_t part = (size_t)(end - p);
        if (part == 0 || (part == 1 && p[0] == '.')) {
            // nothing
        } else if (part == 2 && p[0] == '.' && p[1] == '.') {
            while (len > 0 && out[len - 1] != '/') len--;
            if (len > 0) len--;
        } else {
            if (len + 1 + part + 1 > size) return -1;
            out[len++] = '/';
            memcpy(out + len, p, part);
            len += part;
        }
        p = end;
    }
    if (len == 0) {
        if (size < 2) return -1;
        out[len++] = '/';
    }
    out[len] = 0;
    return (long)len;
}

// A file's inode number. KOS's disk (FAT) has none, and KOS has no hard
// links, so a file is its absolute path: its hash (64-bit FNV-1a) is the
// number. Programs (Java's zip cache, tar, find) compare st_dev and st_ino
// to tell whether two paths are the same file. 0 if path won't fit.
static ino_t path_ino(const char* path) {
    char abs[1024];
    if (__kos_abs_path(path, abs, sizeof abs) < 0) return 0;
    uint64_t h = 0xcbf29ce484222325ULL;
    for (const char* c = abs; *c; c++) {
        h ^= (unsigned char)*c;
        h *= 0x100000001b3ULL;
    }
    return (ino_t)(h ? h : 1);
}

static void to_stat(const kos_stat_t* k, struct stat* st) {
    memset(st, 0, sizeof *st);
    switch (k->kind) {
        case KOS_FOLDER: st->st_mode = S_IFDIR; break;
        case KOS_CONSOLE:
        case KOS_NULL: st->st_mode = S_IFCHR; break;
        case KOS_PIPE: st->st_mode = S_IFIFO; break;
        case KOS_SOCKET: st->st_mode = S_IFSOCK; break;
        default: st->st_mode = S_IFREG; break;
    }
    // The owner may do anything; everyone else what the flags say, with
    // reading counting as running too.
    st->st_mode |= S_IRWXU;
    if (k->flags & 1) st->st_mode |= S_IRGRP | S_IXGRP | S_IROTH | S_IXOTH;
    if (k->flags & 2) st->st_mode |= S_IWGRP | S_IWOTH;
    st->st_nlink = 1;
    st->st_uid = k->owner;
    st->st_size = (off_t)k->size;
    st->st_blksize = 512;
    st->st_blocks = (blkcnt_t)((k->size + 511) / 512);
}

int stat(const char* path, struct stat* st) {
    kos_stat_t k;
    if (stat_or_program(path, &k) < 0) return failed();
    to_stat(&k, st);
    st->st_dev = 1;
    st->st_ino = path_ino(path);
    return 0;
}

int utime(const char* path, const struct utimbuf* times) {
    (void)times;
    struct stat st;
    if (stat(path, &st) < 0) return -1;
    errno = ENOTSUP;
    return -1;
}

int utimes(const char* path, const struct timeval times[2]) {
    (void)times;
    struct stat st;
    if (stat(path, &st) < 0) return -1;
    errno = ENOTSUP;
    return -1;
}

int statvfs(const char* path, struct statvfs* st) {
    (void)st;
    struct stat s;
    if (stat(path, &s) < 0) return -1;
    errno = ENOTSUP;
    return -1;
}

int statfs(const char* path, struct statfs* st) {
    (void)st;
    struct stat s;
    if (stat(path, &s) < 0) return -1;
    errno = ENOTSUP;
    return -1;
}

int fstatfs(int fd, struct statfs* st) {
    (void)fd, (void)st;
    errno = ENOTSUP;
    return -1;
}

int fstatvfs(int fd, struct statvfs* st) {
    (void)fd, (void)st;
    errno = ENOTSUP;
    return -1;
}

int lstat(const char* path, struct stat* st) {
    return stat(path, st);
}

int fstat(int fd, struct stat* st) {
    kos_stat_t k;
    if (fd_stat(fd, &k) < 0) return failed();
    to_stat(&k, st);
    // A file's number is its path's, as stat gives it (the kernel knows
    // the path); anything else (a pipe, a socket, the console) gets a
    // number of its own, on another device.
    char path[512];
    long n = (long)KOS_SVC(0x11, 31, fd, path, sizeof path - 1, 0, 0);
    if (n > 0 && n < (long)sizeof path) {
        path[n] = 0;
        st->st_dev = 1;
        st->st_ino = path_ino(path);
    } else {
        st->st_dev = 2;
        st->st_ino = (ino_t)fd + 1;
    }
    return 0;
}

int mkdir(const char* path, mode_t mode) {
    (void)mode;
    kos_stat_t st;
    if (fs_stat(path, &st) == 0) {
        errno = EEXIST;
        return -1;
    }
    return fs_mkdir(path) < 0 ? failed() : 0;
}

int chmod(const char* path, mode_t mode) {
    return fs_chmod(path, (mode & (S_IROTH | S_IRGRP)) != 0, (mode & (S_IWOTH | S_IWGRP)) != 0) < 0 ? failed() : 0;
}

// chmod of the file fd is open on (the kernel knows its path).
int fchmod(int fd, mode_t mode) {
    char path[512];
    long n = (long)KOS_SVC(0x11, 31, fd, path, sizeof path - 1, 0, 0);
    if (n < 0) return failed();
    if (n >= (long)sizeof path) {
        errno = ENAMETOOLONG;
        return -1;
    }
    path[n] = 0;
    return chmod(path, mode);
}

mode_t umask(mode_t mask) {
    (void)mask;
    return 022;
}

// ---- dirent.h -----------------------------------------------------------------

struct DIR {
    fs_entry_t* entries;
    int count;
    int next;
    struct dirent current;
};

DIR* opendir(const char* path) {
    kos_stat_t st;
    if (fs_stat(path, &st) < 0) {
        failed();
        return NULL;
    }
    if (st.kind != KOS_FOLDER) {
        errno = ENOTDIR;
        return NULL;
    }
    DIR* dir = alloc_z(sizeof(DIR));
    if (!dir) {
        errno = ENOMEM;
        return NULL;
    }
    dir->entries = fs_list(path, &dir->count);
    if (!dir->entries) {
        free(dir);
        failed();
        return NULL;
    }
    return dir;
}

int mkfifo(const char* path, mode_t mode) {
    (void)path, (void)mode;
    errno = ENOTSUP;
    return -1;
}

int dirfd(DIR* dir) {
    (void)dir;
    errno = ENOTSUP;
    return -1;
}

struct dirent* readdir(DIR* dir) {
    if (dir->next >= dir->count) return NULL;
    fs_entry_t* e = &dir->entries[dir->next++];
    dir->current.d_ino = (ino_t)dir->next;
    dir->current.d_type = e->is_dir ? DT_DIR : DT_REG;
    strlcpy(dir->current.d_name, e->name, sizeof dir->current.d_name);
    return &dir->current;
}

void rewinddir(DIR* dir) {
    dir->next = 0;
}

int closedir(DIR* dir) {
    free(dir->entries);
    free(dir);
    return 0;
}

// ---- assert.h -----------------------------------------------------------------

void __assert_fail(const char* expr, const char* file, int line) {
    printf("%s:%d: assertion failed: %s\n", file, line, expr);
    exit(1);
}
