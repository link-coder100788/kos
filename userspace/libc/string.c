#include "string.h"
#include "ctype.h"
#include "sys.h"
#include "errno.h"

void* memcpy(void* dst, const void* src, size_t n) {
    unsigned char* d = dst;
    const unsigned char* s = src;
    // Eight bytes at a time when both are aligned.
    if ((((uintptr_t)d | (uintptr_t)s) & 7) == 0) {
        for (; n >= 8; n -= 8, d += 8, s += 8) *(uint64_t*)d = *(const uint64_t*)s;
    }
    while (n--) *d++ = *s++;
    return dst;
}

void* memmove(void* dst, const void* src, size_t n) {
    unsigned char* d = dst;
    const unsigned char* s = src;
    if (d == s || n == 0) return dst;
    if (d < s || d >= s + n) return memcpy(dst, src, n);
    // Overlapping with dst after src: copy from the end.
    while (n--) d[n] = s[n];
    return dst;
}

void* memset(void* dst, int c, size_t n) {
    unsigned char* d = dst;
    if (((uintptr_t)d & 7) == 0) {
        uint64_t v = (unsigned char)c * 0x0101010101010101ull;
        for (; n >= 8; n -= 8, d += 8) *(uint64_t*)d = v;
    }
    while (n--) *d++ = (unsigned char)c;
    return dst;
}

int memcmp(const void* a, const void* b, size_t n) {
    const unsigned char* x = a;
    const unsigned char* y = b;
    for (size_t i = 0; i < n; i++) {
        if (x[i] != y[i]) return x[i] - y[i];
    }
    return 0;
}

void* memchr(const void* s, int c, size_t n) {
    const unsigned char* p = s;
    for (size_t i = 0; i < n; i++) {
        if (p[i] == (unsigned char)c) return (void*)(p + i);
    }
    return NULL;
}

size_t strlen(const char* s) {
    size_t n = 0;
    while (s[n]) n++;
    return n;
}

size_t strnlen(const char* s, size_t max) {
    size_t n = 0;
    while (n < max && s[n]) n++;
    return n;
}

char* strcpy(char* dst, const char* src) {
    char* d = dst;
    while ((*d++ = *src++)) {}
    return dst;
}

char* strncpy(char* dst, const char* src, size_t n) {
    size_t i = 0;
    for (; i < n && src[i]; i++) dst[i] = src[i];
    for (; i < n; i++) dst[i] = '\0';
    return dst;
}

char* stpncpy(char* dst, const char* src, size_t n) {
    size_t i = 0;
    for (; i < n && src[i]; i++) dst[i] = src[i];
    char* end = dst + i;
    for (; i < n; i++) dst[i] = '\0';
    return end;
}

size_t strlcpy(char* dst, const char* src, size_t size) {
    size_t len = strlen(src);
    if (size > 0) {
        size_t n = len < size - 1 ? len : size - 1;
        memcpy(dst, src, n);
        dst[n] = '\0';
    }
    return len;
}

char* strcat(char* dst, const char* src) {
    strcpy(dst + strlen(dst), src);
    return dst;
}

char* strncat(char* dst, const char* src, size_t n) {
    char* d = dst + strlen(dst);
    size_t i = 0;
    for (; i < n && src[i]; i++) d[i] = src[i];
    d[i] = '\0';
    return dst;
}

int strcmp(const char* a, const char* b) {
    while (*a && *a == *b) a++, b++;
    return (unsigned char)*a - (unsigned char)*b;
}

int strncmp(const char* a, const char* b, size_t n) {
    for (; n > 0; n--, a++, b++) {
        if (*a != *b || !*a) return (unsigned char)*a - (unsigned char)*b;
    }
    return 0;
}

int strcasecmp(const char* a, const char* b) {
    while (*a && tolower(*a) == tolower(*b)) a++, b++;
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

int strncasecmp(const char* a, const char* b, size_t n) {
    for (; n > 0; n--, a++, b++) {
        int x = tolower((unsigned char)*a), y = tolower((unsigned char)*b);
        if (x != y || !x) return x - y;
    }
    return 0;
}

char* strchr(const char* s, int c) {
    for (;; s++) {
        if (*s == (char)c) return (char*)s;
        if (!*s) return NULL;
    }
}

char* strrchr(const char* s, int c) {
    const char* last = NULL;
    for (;; s++) {
        if (*s == (char)c) last = s;
        if (!*s) return (char*)last;
    }
}

char* strstr(const char* haystack, const char* needle) {
    size_t n = strlen(needle);
    for (; *haystack; haystack++) {
        if (strncmp(haystack, needle, n) == 0) return (char*)haystack;
    }
    return n == 0 ? (char*)haystack : NULL;
}

char* strcasestr(const char* haystack, const char* needle) {
    size_t n = strlen(needle);
    for (; *haystack; haystack++) {
        if (strncasecmp(haystack, needle, n) == 0) return (char*)haystack;
    }
    return n == 0 ? (char*)haystack : NULL;
}

size_t strspn(const char* s, const char* accept) {
    size_t n = 0;
    while (s[n] && strchr(accept, s[n])) n++;
    return n;
}

size_t strcspn(const char* s, const char* reject) {
    size_t n = 0;
    while (s[n] && !strchr(reject, s[n])) n++;
    return n;
}

char* strpbrk(const char* s, const char* accept) {
    s += strcspn(s, accept);
    return *s ? (char*)s : NULL;
}

char* strdup(const char* s) {
    return strndup(s, strlen(s));
}

char* strndup(const char* s, size_t n) {
    n = strnlen(s, n);
    char* copy = alloc(n + 1);
    if (!copy) return NULL;
    memcpy(copy, s, n);
    copy[n] = '\0';
    return copy;
}

char* strsep(char** s, const char* delim) {
    char* start = *s;
    if (!start) return NULL;
    char* end = start + strcspn(start, delim);
    if (*end) {
        *end = 0;
        *s = end + 1;
    } else {
        *s = NULL;
    }
    return start;
}

char* strtok_r(char* s, const char* delim, char** save) {
    if (!s) s = *save;
    if (!s) return NULL;
    s += strspn(s, delim);
    if (!*s) {
        *save = NULL;
        return NULL;
    }
    char* end = s + strcspn(s, delim);
    if (*end) {
        *end = '\0';
        *save = end + 1;
    } else {
        *save = NULL;
    }
    return s;
}

char* strtok(char* s, const char* delim) {
    static char* save;
    return strtok_r(s, delim, &save);
}

int strcoll(const char* a, const char* b) {
    return strcmp(a, b);
}

char* strerror(int e) {
    switch (e) {
        case 0: return "no error";
        case EPERM: return "operation not permitted";
        case ENOENT: return "no such file or directory";
        case ESRCH: return "no such process";
        case EINTR: return "interrupted";
        case EIO: return "input/output error";
        case E2BIG: return "argument list too long";
        case ENOEXEC: return "not a program";
        case EBADF: return "bad file descriptor";
        case ECHILD: return "no child processes";
        case EAGAIN: return "resource temporarily unavailable";
        case ENOMEM: return "out of memory";
        case EACCES: return "permission denied";
        case EFAULT: return "bad address";
        case EBUSY: return "busy";
        case EEXIST: return "file exists";
        case EXDEV: return "cross-device link";
        case ENOTDIR: return "not a directory";
        case EISDIR: return "is a directory";
        case EINVAL: return "invalid argument";
        case EMFILE: return "too many open files";
        case ENOTTY: return "not a terminal";
        case ENOSPC: return "no space left on device";
        case ESPIPE: return "illegal seek";
        case EROFS: return "read-only file system";
        case EPIPE: return "broken pipe";
        case EDOM: return "argument out of domain";
        case ERANGE: return "result out of range";
        case ENAMETOOLONG: return "file name too long";
        case ENOSYS: return "not supported on KOS";
        case EOVERFLOW: return "value too large";
        case ENOTEMPTY: return "directory not empty";
        case ENOTSUP: return "not supported";
        case EILSEQ: return "invalid or incomplete multibyte character";
        case ETXTBSY: return "text file busy";
        case ENOLCK: return "no locks available";
        case ENOMSG: return "no message of desired type";
        case EIDRM: return "identifier removed";
        case ENOSTR: return "device not a stream";
        case ENODATA: return "no data available";
        case ETIME: return "timer expired";
        case ENOSR: return "out of streams resources";
        case EREMOTE: return "object is remote";
        case ENOLINK: return "link has been severed";
        case EPROTO: return "protocol error";
        case EMULTIHOP: return "multihop attempted";
        case EBADMSG: return "bad message";
        case ESOCKTNOSUPPORT: return "socket type not supported";
        case EPFNOSUPPORT: return "protocol family not supported";
        case ENETRESET: return "network dropped connection on reset";
        case ETOOMANYREFS: return "too many references";
        case EHOSTDOWN: return "host is down";
        case ESTALE: return "stale file handle";
        case EDQUOT: return "disk quota exceeded";
        case ECANCELED: return "operation canceled";
        case EOWNERDEAD: return "owner died";
        case ENOTRECOVERABLE: return "state not recoverable";
        case ETIMEDOUT: return "timed out";
        case ECONNREFUSED: return "connection refused";
        case ENOTSOCK: return "not a socket";
        case EDESTADDRREQ: return "destination address required";
        case EMSGSIZE: return "message too long";
        case EPROTOTYPE: return "wrong protocol type for socket";
        case ENOPROTOOPT: return "protocol not available";
        case EPROTONOSUPPORT: return "protocol not supported";
        case EAFNOSUPPORT: return "address family not supported";
        case EADDRINUSE: return "address in use";
        case EADDRNOTAVAIL: return "address not available";
        case ENETDOWN: return "network is down";
        case ENETUNREACH: return "network unreachable";
        case ECONNABORTED: return "connection aborted";
        case ECONNRESET: return "connection reset";
        case ENOBUFS: return "no buffer space available";
        case EISCONN: return "already connected";
        case ENOTCONN: return "not connected";
        case ESHUTDOWN: return "socket shut down";
        case EHOSTUNREACH: return "host unreachable";
        case EALREADY: return "operation already in progress";
        case EINPROGRESS: return "operation in progress";
        default: return "unknown error";
    }
}

void bzero(void* dst, size_t n) {
    memset(dst, 0, n);
}
