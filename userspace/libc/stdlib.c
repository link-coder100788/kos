#include "stdlib.h"
#include "string.h"
#include "ctype.h"
#include "math.h"
#include "errno.h"
#include "locale.h"
#include "signal.h"
#include "syscall.h"
#include "sys/mman.h"
#include "spawn.h"
#include "sys/stat.h"
#include "sys/wait.h"
#include "unistd.h"
#include <stdint.h>

void* malloc(size_t size) {
    return alloc(size);
}

void* calloc(size_t n, size_t size) {
    if (size != 0 && n > (size_t)-1 / size) return NULL;
    return alloc_z(n * size);
}

void* realloc(void* ptr, size_t size) {
    if (!ptr) return malloc(size);
    if (size == 0) {
        free(ptr);
        return NULL;
    }
    size_t old = mem_size(ptr);
    if (old >= size) return ptr;
    void* bigger = malloc(size);
    if (!bigger) return NULL;
    memcpy(bigger, ptr, old);
    free(ptr);
    return bigger;
}

// Alignments above the heap's 16 bytes come from mmap: enough address
// space for the size, the alignment and a header just before the block
// saying what to unmap. Pages are only mapped once touched, so the slack
// costs no memory. free(), realloc() and mem_size() know these blocks by
// their address (mmap's window, above the heap): see sys.c.
int posix_memalign(void** out, size_t alignment, size_t size) {
    if (alignment < sizeof(void*) || (alignment & (alignment - 1))) return EINVAL;
    if (alignment <= 16) {
        void* p = alloc(size ? size : 1);
        if (!p) return ENOMEM;
        *out = p;
        return 0;
    }
    if (size > (size_t)-1 / 2 || alignment > (size_t)-1 / 4) return ENOMEM;
    size_t total = size + alignment + sizeof(struct __kos_aligned);
    void* base = mmap(NULL, total, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (base == MAP_FAILED) return ENOMEM;
    uintptr_t at = ((uintptr_t)base + sizeof(struct __kos_aligned) + alignment - 1) & ~(uintptr_t)(alignment - 1);
    struct __kos_aligned* header = (struct __kos_aligned*)at - 1;
    header->base = base;
    header->total = total;
    header->size = size;
    header->magic = __KOS_ALIGNED_MAGIC;
    *out = (void*)at;
    return 0;
}

void* aligned_alloc(size_t alignment, size_t size) {
    void* p;
    if (alignment < sizeof(void*)) alignment = sizeof(void*);
    return posix_memalign(&p, alignment, size) ? NULL : p;
}

void arc4random_buf(void* buf, size_t len) {
    random_bytes(buf, len);
}

int abs(int x) { return x < 0 ? -x : x; }
long labs(long x) { return x < 0 ? -x : x; }
long long llabs(long long x) { return x < 0 ? -x : x; }

// The digits of an unsigned number; *neg says if there was a '-'.
static unsigned long long parse_unsigned(const char* s, char** end, int base, int* neg) {
    const char* p = s;
    while (isspace((unsigned char)*p)) p++;
    *neg = 0;
    if (*p == '-' || *p == '+') *neg = *p++ == '-';
    if ((base == 0 || base == 16) && p[0] == '0' && (p[1] == 'x' || p[1] == 'X') && isxdigit((unsigned char)p[2])) {
        p += 2;
        base = 16;
    } else if (base == 0) {
        base = *p == '0' ? 8 : 10;
    }
    unsigned long long v = 0;
    const char* digits = p;
    for (;; p++) {
        int d;
        if (isdigit((unsigned char)*p)) d = *p - '0';
        else if (isalpha((unsigned char)*p)) d = tolower((unsigned char)*p) - 'a' + 10;
        else break;
        if (d >= base) break;
        v = v * base + d;
    }
    if (end) *end = (char*)(p == digits ? s : p);
    return v;
}

long long strtoll(const char* s, char** end, int base) {
    int neg;
    unsigned long long v = parse_unsigned(s, end, base, &neg);
    return neg ? -(long long)v : (long long)v;
}

unsigned long long strtoull(const char* s, char** end, int base) {
    int neg;
    unsigned long long v = parse_unsigned(s, end, base, &neg);
    return neg ? -v : v;
}

long strtol(const char* s, char** end, int base) { return (long)strtoll(s, end, base); }
unsigned long strtoul(const char* s, char** end, int base) { return (unsigned long)strtoull(s, end, base); }
int atoi(const char* s) { return (int)strtol(s, NULL, 10); }
long atol(const char* s) { return strtol(s, NULL, 10); }

double strtod(const char* s, char** end) {
    const char* p = s;
    while (isspace((unsigned char)*p)) p++;
    int neg = 0;
    if (*p == '-' || *p == '+') neg = *p++ == '-';
    if (strncasecmp(p, "inf", 3) == 0) {
        if (end) *end = (char*)p + (strncasecmp(p, "infinity", 8) == 0 ? 8 : 3);
        return neg ? -INFINITY : INFINITY;
    }
    if (strncasecmp(p, "nan", 3) == 0) {
        if (end) *end = (char*)p + 3;
        return NAN;
    }
    double v = 0;
    int any = 0;
    while (isdigit((unsigned char)*p)) v = v * 10 + (*p++ - '0'), any = 1;
    if (*p == '.') {
        p++;
        double scale = 0.1;
        while (isdigit((unsigned char)*p)) v += (*p++ - '0') * scale, scale /= 10, any = 1;
    }
    if (!any) {
        if (end) *end = (char*)s;
        return 0;
    }
    if ((*p == 'e' || *p == 'E') && (isdigit((unsigned char)p[1]) || ((p[1] == '-' || p[1] == '+') && isdigit((unsigned char)p[2])))) {
        p++;
        int eneg = 0;
        if (*p == '-' || *p == '+') eneg = *p++ == '-';
        int e = 0;
        while (isdigit((unsigned char)*p)) e = e * 10 + (*p++ - '0');
        double f = 1;
        double base = 10;
        // 10^e by squaring.
        for (; e > 0; e >>= 1, base *= base) if (e & 1) f *= base;
        v = eneg ? v / f : v * f;
    }
    if (end) *end = (char*)p;
    return neg ? -v : v;
}

double atof(const char* s) { return strtod(s, NULL); }

float strtof(const char* s, char** end) { return (float)strtod(s, end); }

long double strtold(const char* s, char** end) { return strtod(s, end); }

// Runs `command` with /bin/sh -c and waits for it: its status as waitpid
// gives it, or -1 if the shell couldn't start. system(NULL) says whether
// there's a shell.
int system(const char* command) {
    if (!command) return access("/bin/sh", X_OK) == 0;
    char* argv[] = {"sh", "-c", (char*)command, NULL};
    pid_t pid;
    int err = posix_spawn(&pid, "/bin/sh", NULL, NULL, argv, NULL);
    if (err) {
        errno = err;
        return -1;
    }
    int status;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return -1;
    }
    return status;
}

// ---- locale.h ------------------------------------------------------------------

char* setlocale(int category, const char* locale) {
    (void)category;
    if (!locale || !*locale || !strcmp(locale, "C") || !strcmp(locale, "POSIX")) return "C";
    return NULL;
}

struct lconv* localeconv(void) {
    static struct lconv c = {
        ".", "", "", "", "", "", "", "", "", "",
        127, 127, 127, 127, 127, 127, 127, 127,
        127, 127, 127, 127, 127, 127,
    };
    return &c;
}

// The environment: "name=value" strings, then NULL. It starts as the
// one whoever started this program gave it (the kernel's block, read the
// first time it's needed); strings this library made are each their own
// malloc, which `owned` marks so they can be freed.
char** environ;
static char** env_ours;   // the array below, while environ still points at it
static unsigned char* owned;
static size_t env_len, env_cap;

void __kos_lock(void);
void __kos_unlock(void);
static void env_load_locked(void);
static int setenv_locked(const char* name, const char* value, int overwrite);
static int unsetenv_locked(const char* name);
static int putenv_locked(char* string);

// Reads the environment block (args sub-command 2) into environ.
static void env_load(void) {
    static volatile int loaded;
    if (loaded) return;
    __kos_lock();
    if (loaded) {
        __kos_unlock();
        return;
    }
    env_load_locked();
    loaded = 1;
    __kos_unlock();
}

static void env_load_locked(void) {
    if (environ) return;  // a program set it before we got here
    long len = (long)KOS_SVC(0xa, 2, 0, 0, 0, 0, 0);
    char* block = len > 0 ? malloc(len + 1) : NULL;
    size_t n = 0;
    if (block) {
        KOS_SVC(0xa, 2, block, len, 0, 0, 0);
        block[len] = 0;
        for (long i = 0; i < len; i++)
            if (!block[i]) n++;
    }
    env_cap = n + 8;
    environ = env_ours = calloc(env_cap, sizeof *environ);
    owned = calloc(env_cap, 1);
    if (!environ || !owned) {
        environ = NULL;
        return;
    }
    for (char* p = block; p && p < block + len; p += strlen(p) + 1)
        if (strchr(p, '=')) environ[env_len++] = p;  // the block is never freed
}

int setenv(const char* name, const char* value, int overwrite) {
    __kos_lock();
    int r = setenv_locked(name, value, overwrite);
    __kos_unlock();
    return r;
}

int unsetenv(const char* name) {
    __kos_lock();
    int r = unsetenv_locked(name);
    __kos_unlock();
    return r;
}

int putenv(char* string) {
    __kos_lock();
    int r = putenv_locked(string);
    __kos_unlock();
    return r;
}

void __kos_env_init(void) {
    env_load();
}

// Makes environ an array this library can grow, if it isn't one already
// (a program may point environ at its own).
static int env_own(void) {
    env_load();
    if (environ && environ == env_ours) return 0;
    size_t n = 0;
    while (environ && environ[n]) n++;
    char** copy = calloc(n + 8, sizeof *copy);
    unsigned char* mine = calloc(n + 8, 1);
    if (!copy || !mine) {
        free(copy);
        free(mine);
        errno = ENOMEM;
        return -1;
    }
    for (size_t i = 0; i < n; i++) copy[i] = environ[i];
    free(env_ours);
    free(owned);
    environ = env_ours = copy;
    owned = mine;
    env_len = n;
    env_cap = n + 8;
    return 0;
}

static size_t env_find(const char* name, size_t n) {
    size_t i = 0;
    for (; environ && environ[i]; i++)
        if (!strncmp(environ[i], name, n) && environ[i][n] == '=') return i;
    return (size_t)-1;
}

static int env_name_ok(const char* name) {
    return name && *name && !strchr(name, '=');
}

char* getenv(const char* name) {
    env_load();
    if (!env_name_ok(name)) return NULL;
    size_t n = strlen(name), i = env_find(name, n);
    return i != (size_t)-1 ? environ[i] + n + 1 : NULL;
}

static int setenv_locked(const char* name, const char* value, int overwrite) {
    if (!env_name_ok(name)) {
        errno = EINVAL;
        return -1;
    }
    if (env_own() < 0) return -1;
    size_t n = strlen(name), i = env_find(name, n);
    if (i != (size_t)-1 && !overwrite) return 0;
    size_t vn = strlen(value);
    char* s = malloc(n + vn + 2);
    if (!s) goto nomem;
    memcpy(s, name, n);
    s[n] = '=';
    memcpy(s + n + 1, value, vn + 1);
    if (i != (size_t)-1) {
        if (owned[i]) free(environ[i]);
        environ[i] = s;
        owned[i] = 1;
        return 0;
    }
    if (env_len + 1 >= env_cap) {
        size_t cap = env_cap * 2;
        char** bigger = realloc(environ, cap * sizeof *environ);
        if (!bigger) {
            free(s);
            goto nomem;
        }
        environ = env_ours = bigger;
        unsigned char* more = realloc(owned, cap);
        if (!more) {
            free(s);
            goto nomem;
        }
        memset(more + env_cap, 0, cap - env_cap);
        owned = more;
        env_cap = cap;
    }
    owned[env_len] = 1;
    environ[env_len++] = s;
    environ[env_len] = NULL;
    return 0;
nomem:
    errno = ENOMEM;
    return -1;
}

static int unsetenv_locked(const char* name) {
    if (!env_name_ok(name)) {
        errno = EINVAL;
        return -1;
    }
    if (env_own() < 0) return -1;
    size_t i = env_find(name, strlen(name));
    if (i != (size_t)-1) {
        if (owned[i]) free(environ[i]);
        environ[i] = environ[--env_len];
        owned[i] = owned[env_len];
        environ[env_len] = NULL;
    }
    return 0;
}

static int putenv_locked(char* string) {
    char* eq = string ? strchr(string, '=') : NULL;
    if (!eq || eq == string) {
        errno = EINVAL;
        return -1;
    }
    if (env_own() < 0) return -1;
    size_t i = env_find(string, (size_t)(eq - string));
    if (i != (size_t)-1) {
        if (owned[i]) free(environ[i]);
        environ[i] = string;
        owned[i] = 0;
        return 0;
    }
    // setenv grows the array; then the copy it made is swapped for string.
    *eq = 0;
    int r = setenv_locked(string, eq + 1, 1);
    *eq = '=';
    if (r < 0) return -1;
    i = env_find(string, (size_t)(eq - string));
    free(environ[i]);
    environ[i] = string;
    owned[i] = 0;
    return 0;
}

// (file.c)
long __kos_abs_path(const char* path, char* out, size_t size);

// The absolute path of an existing file: from the current folder, without
// ".", ".." or doubled slashes (KOS has no links to follow). resolved has
// room for PATH_MAX (4096) bytes, or is NULL for a malloc'd one.
char* realpath(const char* path, char* resolved) {
    if (!path) {
        errno = EINVAL;
        return NULL;
    }
    char abs[4096];
    if (__kos_abs_path(path, abs, sizeof abs) < 0) {
        errno = ENAMETOOLONG;
        return NULL;
    }
    struct stat st;
    if (stat(abs, &st) < 0) return NULL;
    size_t len = strlen(abs);
    if (!resolved) {
        resolved = malloc(len + 1);
        if (!resolved) {
            errno = ENOMEM;
            return NULL;
        }
    }
    memcpy(resolved, abs, len + 1);
    return resolved;
}

static void swap_bytes(char* a, char* b, size_t size) {
    while (size--) {
        char t = *a;
        *a++ = *b;
        *b++ = t;
    }
}

// Quicksort, with insertion sort for short runs.
static void sort(char* lo, size_t n, size_t size, int (*compare)(const void*, const void*)) {
    while (n > 12) {
        char* mid = lo + (n / 2) * size;
        char* hi = lo + (n - 1) * size;
        // The median of three goes to the front, as the pivot.
        if (compare(mid, lo) < 0) swap_bytes(mid, lo, size);
        if (compare(hi, lo) < 0) swap_bytes(hi, lo, size);
        if (compare(hi, mid) < 0) swap_bytes(hi, mid, size);
        swap_bytes(lo, mid, size);
        size_t i = 1, j = n - 1;
        for (;;) {
            while (i <= j && compare(lo + i * size, lo) < 0) i++;
            while (j >= i && compare(lo + j * size, lo) > 0) j--;
            if (i >= j) break;
            swap_bytes(lo + i * size, lo + j * size, size);
            i++, j--;
        }
        swap_bytes(lo, lo + j * size, size);
        // Recurse into the smaller side, loop on the bigger one.
        size_t left = j, right = n - j - 1;
        if (left < right) {
            sort(lo, left, size, compare);
            lo += (j + 1) * size;
            n = right;
        } else {
            sort(lo + (j + 1) * size, right, size, compare);
            n = left;
        }
    }
    for (size_t i = 1; i < n; i++) {
        for (size_t k = i; k > 0 && compare(lo + (k - 1) * size, lo + k * size) > 0; k--) {
            swap_bytes(lo + (k - 1) * size, lo + k * size, size);
        }
    }
}

void qsort(void* base, size_t n, size_t size, int (*compare)(const void*, const void*)) {
    if (n > 1 && size > 0) sort(base, n, size, compare);
}

void* bsearch(const void* key, const void* base, size_t n, size_t size, int (*compare)(const void*, const void*)) {
    const char* lo = base;
    while (n > 0) {
        const char* mid = lo + (n / 2) * size;
        int c = compare(key, mid);
        if (c == 0) return (void*)mid;
        if (c > 0) {
            lo = mid + size;
            n -= n / 2 + 1;
        } else {
            n /= 2;
        }
    }
    return NULL;
}

// xorshift64*; seeded from the hardware on first use.
static uint64_t rand_state;

void srand(unsigned int seed) {
    rand_state = seed * 0x9e3779b97f4a7c15ull + 1;
}

int rand(void) {
    if (rand_state == 0) {
        rand_state = random_u64() | 1;
    }
    rand_state ^= rand_state >> 12;
    rand_state ^= rand_state << 25;
    rand_state ^= rand_state >> 27;
    return (int)((rand_state * 0x2545f4914f6cdd1dull) >> 33);
}

int rand_range(int lo, int hi) {
    if (hi <= lo) return lo;
    return lo + (int)((unsigned)rand() % (unsigned)(hi - lo + 1));
}
