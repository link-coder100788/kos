// POSIX 2008's locale objects (locale.h) and the *_l functions that take
// one, for C++'s <locale>: KOS has the one "C" locale, so a locale_t is
// always that one and each *_l function is its plain version. Also a few
// odds and ends software expects: strxfrm, strerror_r, lldiv,
// quick_exit, getentropy.

#include "locale.h"
#include "stdlib.h"
#include "string.h"
#include "time.h"
#include "errno.h"
#include "unistd.h"
#include "sys.h"

// ---- locale objects -------------------------------------------------------------

struct __kos_locale {
    int unused;
};

static struct __kos_locale c_locale;
// The calling thread's (uselocale): always C, so one variable does.
static locale_t current = LC_GLOBAL_LOCALE;

static int is_c(const char* name) {
    return !name || !*name || !strcmp(name, "C") || !strcmp(name, "POSIX") ||
           !strcmp(name, "C.UTF-8") || !strcmp(name, "C.utf8");
}

locale_t newlocale(int category_mask, const char* name, locale_t base) {
    (void)base;
    if (category_mask & ~LC_ALL_MASK) {
        errno = EINVAL;
        return (locale_t)0;
    }
    if (!is_c(name)) {
        errno = ENOENT;
        return (locale_t)0;
    }
    return &c_locale;
}

locale_t duplocale(locale_t locale) {
    (void)locale;
    return &c_locale;
}

void freelocale(locale_t locale) {
    (void)locale;
}

locale_t uselocale(locale_t locale) {
    locale_t was = current;
    if (locale) current = locale;
    return was;
}

// ---- the *_l functions -------------------------------------------------------

long strtol_l(const char* s, char** end, int base, locale_t l) {
    (void)l;
    return strtol(s, end, base);
}

unsigned long strtoul_l(const char* s, char** end, int base, locale_t l) {
    (void)l;
    return strtoul(s, end, base);
}

long long strtoll_l(const char* s, char** end, int base, locale_t l) {
    (void)l;
    return strtoll(s, end, base);
}

unsigned long long strtoull_l(const char* s, char** end, int base, locale_t l) {
    (void)l;
    return strtoull(s, end, base);
}

double strtod_l(const char* s, char** end, locale_t l) {
    (void)l;
    return strtod(s, end);
}

float strtof_l(const char* s, char** end, locale_t l) {
    (void)l;
    return strtof(s, end);
}

long double strtold_l(const char* s, char** end, locale_t l) {
    (void)l;
    return strtold(s, end);
}

int strcoll_l(const char* a, const char* b, locale_t l) {
    (void)l;
    return strcoll(a, b);
}

size_t strxfrm(char* to, const char* from, size_t n) {
    size_t len = strlen(from);
    if (n) {
        size_t copy = len < n ? len : n - 1;
        memcpy(to, from, copy);
        to[copy] = 0;
    }
    return len;
}

size_t strxfrm_l(char* to, const char* from, size_t n, locale_t l) {
    (void)l;
    return strxfrm(to, from, n);
}

size_t strftime_l(char* buf, size_t size, const char* format, const struct tm* tm, locale_t l) {
    (void)l;
    return strftime(buf, size, format, tm);
}

// ---- odds and ends -------------------------------------------------------------

int strerror_r(int e, char* buf, size_t n) {
    const char* text = strerror(e);
    size_t len = strlen(text);
    if (!n) return ERANGE;
    size_t copy = len < n ? len : n - 1;
    memcpy(buf, text, copy);
    buf[copy] = 0;
    return copy < len ? ERANGE : 0;
}

div_t div(int n, int d) {
    div_t r = {n / d, n % d};
    return r;
}

ldiv_t ldiv(long n, long d) {
    ldiv_t r = {n / d, n % d};
    return r;
}

// glibc's name for the POSIX strerror_r (OpenJDK calls it).
int __xpg_strerror_r(int e, char* buf, size_t n) {
    return strerror_r(e, buf, n);
}

lldiv_t lldiv(long long n, long long d) {
    lldiv_t r = {n / d, n % d};
    return r;
}

static void (*quick[32])(void);
static int n_quick;

int at_quick_exit(void (*f)(void)) {
    if (n_quick == 32) return -1;
    quick[n_quick++] = f;
    return 0;
}

void quick_exit(int status) {
    while (n_quick > 0) quick[--n_quick]();
    _Exit(status);
}

int getentropy(void* buf, size_t n) {
    if (n > 256) {
        errno = EIO;
        return -1;
    }
    if (random_bytes(buf, n) < 0) {
        errno = EIO;
        return -1;
    }
    return 0;
}

// ---- caches -------------------------------------------------------------------------
// __builtin___clear_cache calls this: makes the instructions written to
// start..end visible to instruction fetch (a JIT, after writing code),
// by cleaning the data cache and invalidating the instruction cache over
// it (the kernel lets programs do both, and read CTR_EL0 for the lines).
#ifndef __TINYC__
void __clear_cache(void* start, void* end) {
    unsigned long ctr;
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
    unsigned long dline = 4UL << ((ctr >> 16) & 15), iline = 4UL << (ctr & 15);
    unsigned long from = (unsigned long)start, to = (unsigned long)end;
    // IDC/DIC: the hardware keeps the caches coherent without one or both.
    if (!(ctr & (1UL << 28)))
        for (unsigned long a = from & ~(dline - 1); a < to; a += dline) __asm__ volatile("dc cvau, %0" ::"r"(a) : "memory");
    __asm__ volatile("dsb ish" ::: "memory");
    if (!(ctr & (1UL << 29)))
        for (unsigned long a = from & ~(iline - 1); a < to; a += iline) __asm__ volatile("ic ivau, %0" ::"r"(a) : "memory");
    __asm__ volatile("dsb ish\n\tisb" ::: "memory");
}
#endif
