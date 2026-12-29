// Linux's own interfaces that ported software (OpenJDK's HotSpot) uses,
// as far as KOS can do them: syscall() by number, futexes through it,
// flock, glibc's malloc extras, getifaddrs and login records. Each
// header says what's missing.

#include "sys/syscall.h"
#include "linux/futex.h"
#include "sys/file.h"
#include "malloc.h"
#include "ifaddrs.h"
#include "utmpx.h"
#include "errno.h"
#include "stdarg.h"
#include "stdint.h"
#include "time.h"
#include "unistd.h"
#include "sys.h"
#include "syscall.h"

pid_t gettid(void);

static long futex(uint32_t* addr, int op, uint32_t val, const struct timespec* timeout) {
    switch (op & ~(FUTEX_PRIVATE_FLAG | FUTEX_CLOCK_REALTIME)) {
        case FUTEX_WAIT: {
            uint64_t ns = timeout ? (uint64_t)timeout->tv_sec * 1000000000ULL + (uint64_t)timeout->tv_nsec : (uint64_t)-1;
            uint64_t r = KOS_SVC(0xd, 23, addr, val, ns, 0, 0);
            if (r == 0) return 0;
            errno = r == (uint64_t)-2 ? ETIMEDOUT : r == (uint64_t)-3 ? EINTR : EAGAIN;
            return -1;
        }
        case FUTEX_WAKE:
            return (long)KOS_SVC(0xd, 24, addr, val, 0, 0, 0);
        default:
            errno = ENOSYS;
            return -1;
    }
}

long syscall(long number, ...) {
    va_list ap;
    va_start(ap, number);
    long r;
    switch (number) {
        case SYS_gettid: r = gettid(); break;
        case SYS_getpid: r = getpid(); break;
        case SYS_getppid: r = getppid(); break;
        case SYS_futex: {
            uint32_t* addr = va_arg(ap, uint32_t*);
            int op = va_arg(ap, int);
            uint32_t val = va_arg(ap, uint32_t);
            const struct timespec* timeout = va_arg(ap, const struct timespec*);
            r = futex(addr, op, val, timeout);
            break;
        }
        default:
            errno = ENOSYS;
            r = -1;
    }
    va_end(ap);
    return r;
}

int flock(int fd, int op) {
    (void)fd, (void)op;
    return 0;
}

struct mallinfo2 mallinfo2(void) {
    struct mallinfo2 m = {0};
    size_t total = mem_total(), free_bytes = mem_free();
    m.arena = total;
    m.fordblks = free_bytes;
    m.uordblks = total > free_bytes ? total - free_bytes : 0;
    return m;
}

struct mallinfo mallinfo(void) {
    struct mallinfo2 m2 = mallinfo2();
    struct mallinfo m = {0};
    m.arena = (int)m2.arena;
    m.fordblks = (int)m2.fordblks;
    m.uordblks = (int)m2.uordblks;
    return m;
}

int malloc_trim(size_t pad) {
    (void)pad;
    return 0;
}

size_t malloc_usable_size(void* p) {
    return p ? mem_size(p) : 0;
}

int getifaddrs(struct ifaddrs** list) {
    *list = NULL;
    return 0;
}

void freeifaddrs(struct ifaddrs* list) {
    (void)list;
}

void setutxent(void) {}

struct utmpx* getutxent(void) {
    return NULL;
}

void endutxent(void) {}

// ---- odds and ends ------------------------------------------------------------------
#include "stdio.h"
#include "stdlib.h"
#include "string.h"
#include "fcntl.h"
#include "sys/mman.h"
#include "sys/stat.h"

void __kos_lock(void);
void __kos_unlock(void);

void flockfile(FILE* f) {
    (void)f;
    __kos_lock();
}

void funlockfile(FILE* f) {
    (void)f;
    __kos_unlock();
}

int ftrylockfile(FILE* f) {
    (void)f;
    __kos_lock();
    return 0;
}

int mincore(void* addr, size_t len, unsigned char* vec) {
    (void)addr;
    size_t pages = (len + 4095) / 4096;
    for (size_t i = 0; i < pages; i++) vec[i] = 1;
    return 0;
}

int fchdir(int fd) {
    char path[512];
    long n = (long)KOS_SVC(0x11, 31, fd, path, sizeof path - 1, 0, 0);
    if (n < 0 || n >= (long)sizeof path) {
        errno = ENOTDIR;
        return -1;
    }
    path[n] = 0;
    return chdir(path);
}

int posix_fallocate(int fd, off_t offset, off_t len) {
    struct stat st;
    if (fstat(fd, &st) < 0) return errno;
    if (offset + len > st.st_size && ftruncate(fd, offset + len) < 0) return errno;
    return 0;
}

// Replaces the XXXXXX at the end of t with random letters and digits.
static int fill_template(char* t) {
    size_t n = strlen(t);
    if (n < 6 || strcmp(t + n - 6, "XXXXXX")) {
        errno = EINVAL;
        return -1;
    }
    static const char chars[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    unsigned char r[6];
    random_bytes(r, sizeof r);
    for (int i = 0; i < 6; i++) t[n - 6 + i] = chars[r[i] % (sizeof chars - 1)];
    return 0;
}

int mkstemp(char* t) {
    char copy[512];
    size_t n = strlen(t);
    if (n >= sizeof copy) {
        errno = ENAMETOOLONG;
        return -1;
    }
    memcpy(copy, t, n + 1);
    for (int tries = 0; tries < 100; tries++) {
        memcpy(t, copy, n + 1);
        if (fill_template(t) < 0) return -1;
        int fd = open(t, O_RDWR | O_CREAT | O_EXCL, 0600);
        if (fd >= 0 || errno != EEXIST) return fd;
    }
    errno = EEXIST;
    return -1;
}

char* mkdtemp(char* t) {
    char copy[512];
    size_t n = strlen(t);
    if (n >= sizeof copy) {
        errno = ENAMETOOLONG;
        return NULL;
    }
    memcpy(copy, t, n + 1);
    for (int tries = 0; tries < 100; tries++) {
        memcpy(t, copy, n + 1);
        if (fill_template(t) < 0) return NULL;
        if (mkdir(t, 0700) == 0) return t;
        if (errno != EEXIST) return NULL;
    }
    return NULL;
}

// ---- sys/shm.h, sys/prctl.h, sys/sendfile.h, sys/sysinfo.h ------------------------------
#include "sys/shm.h"
#include "sys/prctl.h"
#include "sys/sendfile.h"
#include "sys/sysinfo.h"
#include "pthread.h"

int shmget(key_t key, size_t size, int flags) {
    (void)key, (void)size, (void)flags;
    errno = ENOSYS;
    return -1;
}

void* shmat(int id, const void* addr, int flags) {
    (void)id, (void)addr, (void)flags;
    errno = ENOSYS;
    return (void*)-1;
}

int shmdt(const void* addr) {
    (void)addr;
    errno = ENOSYS;
    return -1;
}

int shmctl(int id, int cmd, struct shmid_ds* buf) {
    (void)id, (void)cmd, (void)buf;
    errno = ENOSYS;
    return -1;
}

int prctl(int option, ...) {
    va_list ap;
    va_start(ap, option);
    int r = 0;
    if (option == PR_SET_NAME) {
        r = pthread_setname_np(pthread_self(), va_arg(ap, const char*)) ? -1 : 0;
    } else if (option == PR_GET_NAME) {
        r = pthread_getname_np(pthread_self(), va_arg(ap, char*), 16) ? -1 : 0;
    } else {
        errno = EINVAL;
        r = -1;
    }
    va_end(ap);
    return r;
}

ssize_t sendfile(int out, int in, off_t* offset, size_t count) {
    char buf[16384];
    size_t done = 0;
    off_t was = 0;
    if (offset) {
        was = lseek(in, 0, SEEK_CUR);
        if (lseek(in, *offset, SEEK_SET) < 0) return -1;
    }
    while (done < count) {
        size_t want = count - done < sizeof buf ? count - done : sizeof buf;
        ssize_t got = read(in, buf, want);
        if (got <= 0) break;
        ssize_t put = write(out, buf, (size_t)got);
        if (put < 0) {
            if (!done) return -1;
            break;
        }
        done += (size_t)put;
        if (put < got) break;
    }
    if (offset) {
        *offset += (off_t)done;
        lseek(in, was, SEEK_SET);
    }
    return (ssize_t)done;
}

int sysinfo(struct sysinfo* info) {
    memset(info, 0, sizeof *info);
    info->uptime = (long)(uptime_ms() / 1000);
    info->totalram = mem_total();
    info->freeram = mem_free();
    info->procs = 1;
    info->mem_unit = 1;
    return 0;
}

int get_nprocs(void) {
    return (int)sysconf(_SC_NPROCESSORS_ONLN);
}

int get_nprocs_conf(void) {
    return (int)sysconf(_SC_NPROCESSORS_CONF);
}

// ---- sched.h's affinity, confstr, getloadavg, pthread_getcpuclockid -----------------------
#include "sched.h"

int __kos_cpu_count(size_t size, const cpu_set_t* set) {
    int n = 0;
    for (size_t i = 0; i < size / sizeof(unsigned long); i++) n += __builtin_popcountl(set->__bits[i]);
    return n;
}

int sched_getaffinity(pid_t pid, size_t size, cpu_set_t* set) {
    (void)pid;
    memset(set, 0, size);
    long cores = sysconf(_SC_NPROCESSORS_ONLN);
    for (long i = 0; i < cores && (size_t)i < size * 8; i++) set->__bits[i / 64] |= 1UL << (i % 64);
    return 0;
}

int sched_setaffinity(pid_t pid, size_t size, const cpu_set_t* set) {
    (void)pid, (void)size, (void)set;
    return 0;
}

size_t confstr(int name, char* buf, size_t len) {
    if (name != _CS_PATH) {
        errno = EINVAL;
        return 0;
    }
    const char* v = "/bin";
    if (buf && len) {
        size_t n = strlen(v) < len - 1 ? strlen(v) : len - 1;
        memcpy(buf, v, n);
        buf[n] = 0;
    }
    return strlen(v) + 1;
}

int getloadavg(double loads[], int n) {
    (void)loads, (void)n;
    return -1;
}

int pthread_getcpuclockid(pthread_t thread, clockid_t* clock) {
    if (!pthread_equal(thread, pthread_self())) return ESRCH;
    *clock = CLOCK_THREAD_CPUTIME_ID;
    return 0;
}

int posix_fadvise(int fd, off_t offset, off_t len, int advice) {
    (void)fd, (void)offset, (void)len, (void)advice;
    return 0;
}

ssize_t getdelim(char** line, size_t* size, int delim, FILE* f) {
    if (!*line || !*size) {
        *size = 128;
        *line = malloc(*size);
        if (!*line) return -1;
    }
    size_t n = 0;
    int c;
    while ((c = fgetc(f)) != EOF) {
        if (n + 2 > *size) {
            size_t bigger = *size * 2;
            char* p = realloc(*line, bigger);
            if (!p) return -1;
            *line = p;
            *size = bigger;
        }
        (*line)[n++] = (char)c;
        if (c == delim) break;
    }
    if (n == 0) return -1;
    (*line)[n] = 0;
    return (ssize_t)n;
}

ssize_t getline(char** line, size_t* size, FILE* f) {
    return getdelim(line, size, '\n', f);
}

// ---- not on KOS yet: epoll, eventfd, inotify, extended attributes, mounts ---------
#include "sys/epoll.h"
#include "sys/eventfd.h"
#include "sys/inotify.h"
#include "sys/xattr.h"
#include "mntent.h"

#define NOT_YET(ret) do { errno = ENOSYS; return ret; } while (0)
int epoll_create(int size) { (void)size; NOT_YET(-1); }
int epoll_create1(int flags) { (void)flags; NOT_YET(-1); }
int epoll_ctl(int epfd, int op, int fd, struct epoll_event* event) { (void)epfd, (void)op, (void)fd, (void)event; NOT_YET(-1); }
int epoll_wait(int epfd, struct epoll_event* events, int max, int timeout) { (void)epfd, (void)events, (void)max, (void)timeout; NOT_YET(-1); }
int eventfd(unsigned int initval, int flags) { (void)initval, (void)flags; NOT_YET(-1); }
int inotify_init(void) { NOT_YET(-1); }
int inotify_init1(int flags) { (void)flags; NOT_YET(-1); }
int inotify_add_watch(int fd, const char* path, uint32_t mask) { (void)fd, (void)path, (void)mask; NOT_YET(-1); }
int inotify_rm_watch(int fd, int wd) { (void)fd, (void)wd; NOT_YET(-1); }

#define NO_XATTR(ret) do { errno = ENOTSUP; return ret; } while (0)
ssize_t getxattr(const char* path, const char* name, void* value, size_t size) { (void)path, (void)name, (void)value, (void)size; NO_XATTR(-1); }
ssize_t fgetxattr(int fd, const char* name, void* value, size_t size) { (void)fd, (void)name, (void)value, (void)size; NO_XATTR(-1); }
int setxattr(const char* path, const char* name, const void* value, size_t size, int flags) { (void)path, (void)name, (void)value, (void)size, (void)flags; NO_XATTR(-1); }
int fsetxattr(int fd, const char* name, const void* value, size_t size, int flags) { (void)fd, (void)name, (void)value, (void)size, (void)flags; NO_XATTR(-1); }
int fremovexattr(int fd, const char* name) { (void)fd, (void)name; NO_XATTR(-1); }
ssize_t flistxattr(int fd, char* list, size_t size) { (void)fd, (void)list, (void)size; NO_XATTR(-1); }

FILE* setmntent(const char* path, const char* mode) { (void)path, (void)mode; errno = ENOENT; return NULL; }
struct mntent* getmntent(FILE* f) { (void)f; return NULL; }
struct mntent* getmntent_r(FILE* f, struct mntent* m, char* buf, int size) { (void)f, (void)m, (void)buf, (void)size; return NULL; }
int endmntent(FILE* f) { (void)f; return 1; }
char* hasmntopt(const struct mntent* m, const char* opt) { (void)m, (void)opt; return NULL; }

// ---- getauxval -------------------------------------------------------------------
#include "sys/auxv.h"

unsigned long getauxval(unsigned long type) {
    switch (type) {
        case AT_HWCAP: return (unsigned long)KOS_SVC(0xd, 44, 0, 0, 0, 0, 0);
        case AT_HWCAP2: return (unsigned long)KOS_SVC(0xd, 44, 1, 0, 0, 0, 0);
        case AT_PAGESZ: return 4096;
        case AT_CLKTCK: return 100;
        case AT_SECURE: return 0;
        default: errno = ENOENT; return 0;
    }
}
