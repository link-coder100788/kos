// The rest of wchar.h and wctype.h's *_l: wide strings, numbers,
// formatting, scanning, and wide I/O over UTF-8 streams. A wchar_t holds
// one Unicode code point (wchar.c converts to and from UTF-8). Formatting
// and number parsing go through the narrow functions: the format or text
// is converted to UTF-8, handled, and the result converted back.

#include "wchar.h"
#include "wctype.h"
#include "stdio.h"
#include "stdlib.h"
#include "string.h"
#include "errno.h"
#include "time.h"

// ---- strings ----------------------------------------------------------------------

size_t wcsnlen(const wchar_t* s, size_t max) {
    size_t n = 0;
    while (n < max && s[n]) n++;
    return n;
}

int wcsncmp(const wchar_t* a, const wchar_t* b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
        if (!a[i]) return 0;
    }
    return 0;
}

int wcscasecmp(const wchar_t* a, const wchar_t* b) {
    for (;; a++, b++) {
        wint_t x = towlower(*a), y = towlower(*b);
        if (x != y) return x < y ? -1 : 1;
        if (!x) return 0;
    }
}

wchar_t* wcsncpy(wchar_t* to, const wchar_t* from, size_t n) {
    size_t i = 0;
    for (; i < n && from[i]; i++) to[i] = from[i];
    for (; i < n; i++) to[i] = 0;
    return to;
}

wchar_t* wcscat(wchar_t* to, const wchar_t* from) {
    wcscpy(to + wcslen(to), from);
    return to;
}

wchar_t* wcsncat(wchar_t* to, const wchar_t* from, size_t n) {
    wchar_t* end = to + wcslen(to);
    size_t i = 0;
    for (; i < n && from[i]; i++) end[i] = from[i];
    end[i] = 0;
    return to;
}

wchar_t* wcsrchr(const wchar_t* s, wchar_t c) {
    const wchar_t* last = NULL;
    for (;; s++) {
        if (*s == c) last = s;
        if (!*s) return (wchar_t*)last;
    }
}

wchar_t* wcsstr(const wchar_t* hay, const wchar_t* needle) {
    size_t n = wcslen(needle);
    if (!n) return (wchar_t*)hay;
    for (; *hay; hay++)
        if (!wmemcmp(hay, needle, n) && wcsnlen(hay, n) == n) return (wchar_t*)hay;
    return NULL;
}

wchar_t* wcspbrk(const wchar_t* s, const wchar_t* set) {
    for (; *s; s++)
        if (wcschr(set, *s)) return (wchar_t*)s;
    return NULL;
}

size_t wcsspn(const wchar_t* s, const wchar_t* set) {
    size_t n = 0;
    while (s[n] && wcschr(set, s[n])) n++;
    return n;
}

size_t wcscspn(const wchar_t* s, const wchar_t* set) {
    size_t n = 0;
    while (s[n] && !wcschr(set, s[n])) n++;
    return n;
}

wchar_t* wcstok(wchar_t* s, const wchar_t* delim, wchar_t** save) {
    if (!s) s = *save;
    s += wcsspn(s, delim);
    if (!*s) {
        *save = s;
        return NULL;
    }
    wchar_t* end = s + wcscspn(s, delim);
    if (*end) *end++ = 0;
    *save = end;
    return s;
}

wchar_t* wcsdup(const wchar_t* s) {
    size_t n = wcslen(s) + 1;
    wchar_t* d = malloc(n * sizeof *d);
    if (d) wmemcpy(d, s, n);
    return d;
}

int wcscoll(const wchar_t* a, const wchar_t* b) {
    return wcscmp(a, b);
}

size_t wcsxfrm(wchar_t* to, const wchar_t* from, size_t n) {
    size_t len = wcslen(from);
    if (n) {
        size_t copy = len < n ? len : n - 1;
        wmemcpy(to, from, copy);
        to[copy] = 0;
    }
    return len;
}

int wcscoll_l(const wchar_t* a, const wchar_t* b, locale_t l) {
    (void)l;
    return wcscoll(a, b);
}

size_t wcsxfrm_l(wchar_t* to, const wchar_t* from, size_t n, locale_t l) {
    (void)l;
    return wcsxfrm(to, from, n);
}

wchar_t* wmemchr(const wchar_t* s, wchar_t c, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (s[i] == c) return (wchar_t*)s + i;
    return NULL;
}

int wmemcmp(const wchar_t* a, const wchar_t* b, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
    return 0;
}

wchar_t* wmemcpy(wchar_t* to, const wchar_t* from, size_t n) {
    return memcpy(to, from, n * sizeof *to);
}

wchar_t* wmemmove(wchar_t* to, const wchar_t* from, size_t n) {
    return memmove(to, from, n * sizeof *to);
}

wchar_t* wmemset(wchar_t* s, wchar_t c, size_t n) {
    for (size_t i = 0; i < n; i++) s[i] = c;
    return s;
}

// ---- conversions with limits ---------------------------------------------------------

size_t mbsnrtowcs(wchar_t* to, const char** from, size_t nms, size_t n, mbstate_t* state) {
    (void)state;
    const char* s = *from;
    const char* end = s + nms;
    size_t count = 0;
    while (s < end && (!to || count < n)) {
        wchar_t c;
        mbstate_t st = {0};
        size_t k = mbrtowc(&c, s, (size_t)(end - s), &st);
        if (k == (size_t)-1) {
            *from = s;
            errno = EILSEQ;
            return (size_t)-1;
        }
        if (k == (size_t)-2) break;  // a character cut short at the limit
        if (to) to[count] = c;
        if (c == 0) {
            if (to) *from = NULL;
            return count;
        }
        count++;
        s += k;
    }
    if (to) *from = s;
    return count;
}

size_t wcsnrtombs(char* to, const wchar_t** from, size_t nwc, size_t n, mbstate_t* state) {
    (void)state;
    const wchar_t* s = *from;
    size_t count = 0;
    for (size_t i = 0; i < nwc; i++, s++) {
        char buf[MB_CUR_MAX];
        mbstate_t st = {0};
        size_t k = wcrtomb(buf, *s, &st);
        if (k == (size_t)-1) {
            *from = s;
            errno = EILSEQ;
            return (size_t)-1;
        }
        if (*s == 0) {
            if (to && count < n) to[count] = 0;
            if (to) *from = NULL;
            return count;
        }
        if (to) {
            if (count + k > n) break;
            memcpy(to + count, buf, k);
        }
        count += k;
    }
    if (to) *from = s;
    return count;
}

// ---- UTF-8 <-> wide helpers ------------------------------------------------------

// A UTF-8 copy of the wide string s (NULL if out of memory), and how
// many bytes each of its first `upto` wide characters took (for mapping
// a narrow end pointer back): *bytes_of[i] is where character i starts.
static char* narrow(const wchar_t* s, size_t** starts) {
    size_t n = wcslen(s);
    char* out = malloc(n * MB_CUR_MAX + 1);
    size_t* at = starts ? malloc((n + 1) * sizeof *at) : NULL;
    if (!out || (starts && !at)) {
        free(out);
        free(at);
        return NULL;
    }
    size_t len = 0;
    for (size_t i = 0; i < n; i++) {
        if (at) at[i] = len;
        mbstate_t st = {0};
        size_t k = wcrtomb(out + len, s[i], &st);
        if (k == (size_t)-1) out[len] = '?', k = 1;
        len += k;
    }
    if (at) at[n] = len;
    out[len] = 0;
    if (starts) *starts = at;
    return out;
}

// Converts UTF-8 `s` into buf (n wide characters, NUL included): how
// many it wrote, or -1 if it didn't all fit.
static int widen(wchar_t* buf, size_t n, const char* s) {
    size_t count = 0;
    while (*s) {
        wchar_t c;
        mbstate_t st = {0};
        size_t k = mbrtowc(&c, s, strlen(s), &st);
        if (k == (size_t)-1 || k == (size_t)-2) c = 0xfffd, k = 1;
        if (count + 1 >= n) {
            if (n) buf[n - 1] = 0;
            return -1;
        }
        buf[count++] = c;
        s += k;
    }
    if (n) buf[count] = 0;
    return (int)count;
}

// The wide position matching the narrow end pointer `end` in `narrowed`.
static wchar_t* wide_end(const wchar_t* s, const char* narrowed, const char* end, const size_t* starts) {
    size_t off = (size_t)(end - narrowed);
    size_t i = 0;
    while (s[i] && starts[i] < off) i++;
    return (wchar_t*)s + i;
}

// ---- numbers ------------------------------------------------------------------------

#define WCSTO(name, type, call)                                         \
    type name {                                                         \
        size_t* starts;                                                 \
        char* n = narrow(s, &starts);                                   \
        if (!n) {                                                       \
            if (end) *end = (wchar_t*)s;                                \
            errno = ENOMEM;                                             \
            return 0;                                                   \
        }                                                               \
        char* e;                                                        \
        type r = call;                                                  \
        if (end) *end = wide_end(s, n, e, starts);                      \
        free(n);                                                        \
        free(starts);                                                   \
        return r;                                                       \
    }

WCSTO(wcstol(const wchar_t* s, wchar_t** end, int base), long, strtol(n, &e, base))
WCSTO(wcstoll(const wchar_t* s, wchar_t** end, int base), long long, strtoll(n, &e, base))
WCSTO(wcstoul(const wchar_t* s, wchar_t** end, int base), unsigned long, strtoul(n, &e, base))
WCSTO(wcstoull(const wchar_t* s, wchar_t** end, int base), unsigned long long, strtoull(n, &e, base))
WCSTO(wcstod(const wchar_t* s, wchar_t** end), double, strtod(n, &e))
WCSTO(wcstof(const wchar_t* s, wchar_t** end), float, strtof(n, &e))
WCSTO(wcstold(const wchar_t* s, wchar_t** end), long double, strtold(n, &e))

// ---- formatting ---------------------------------------------------------------------

int vswprintf(wchar_t* buf, size_t n, const wchar_t* format, va_list args) {
    char* f = narrow(format, NULL);
    if (!f) {
        errno = ENOMEM;
        return -1;
    }
    char* out = NULL;
    int len = vasprintf(&out, f, args);
    free(f);
    if (len < 0) return -1;
    int r = widen(buf, n, out);
    free(out);
    if (r < 0) errno = EOVERFLOW;
    return r;
}

int swprintf(wchar_t* buf, size_t n, const wchar_t* format, ...) {
    va_list ap;
    va_start(ap, format);
    int r = vswprintf(buf, n, format, ap);
    va_end(ap);
    return r;
}

int vfwprintf(FILE* fp, const wchar_t* format, va_list args) {
    char* f = narrow(format, NULL);
    if (!f) {
        errno = ENOMEM;
        return -1;
    }
    char* out = NULL;
    int len = vasprintf(&out, f, args);
    free(f);
    if (len < 0) return -1;
    size_t written = fwrite(out, 1, (size_t)len, fp);
    // The count is in wide characters.
    int chars = 0;
    for (int i = 0; i < len; i++)
        if (((unsigned char)out[i] & 0xc0) != 0x80) chars++;
    free(out);
    return written == (size_t)len ? chars : -1;
}

int fwprintf(FILE* f, const wchar_t* format, ...) {
    va_list ap;
    va_start(ap, format);
    int r = vfwprintf(f, format, ap);
    va_end(ap);
    return r;
}

int vwprintf(const wchar_t* format, va_list args) {
    return vfwprintf(stdout, format, args);
}

int wprintf(const wchar_t* format, ...) {
    va_list ap;
    va_start(ap, format);
    int r = vfwprintf(stdout, format, ap);
    va_end(ap);
    return r;
}

// ---- scanning ------------------------------------------------------------------------
// The input and format are made UTF-8 and scanned with vsscanf: %s and %c
// fill char buffers (%ls and %lc aren't supported).

int vswscanf(const wchar_t* s, const wchar_t* format, va_list args) {
    char* in = narrow(s, NULL);
    char* f = narrow(format, NULL);
    int r = in && f ? vsscanf(in, f, args) : EOF;
    free(in);
    free(f);
    return r;
}

int swscanf(const wchar_t* s, const wchar_t* format, ...) {
    va_list ap;
    va_start(ap, format);
    int r = vswscanf(s, format, ap);
    va_end(ap);
    return r;
}

int vfwscanf(FILE* fp, const wchar_t* format, va_list args) {
    char* f = narrow(format, NULL);
    int r = f ? vfscanf(fp, f, args) : EOF;
    free(f);
    return r;
}

int fwscanf(FILE* f, const wchar_t* format, ...) {
    va_list ap;
    va_start(ap, format);
    int r = vfwscanf(f, format, ap);
    va_end(ap);
    return r;
}

int vwscanf(const wchar_t* format, va_list args) {
    return vfwscanf(stdin, format, args);
}

int wscanf(const wchar_t* format, ...) {
    va_list ap;
    va_start(ap, format);
    int r = vfwscanf(stdin, format, ap);
    va_end(ap);
    return r;
}

// ---- wide I/O --------------------------------------------------------------------------

wint_t fgetwc(FILE* f) {
    char buf[MB_CUR_MAX];
    int c = fgetc(f);
    if (c == EOF) return WEOF;
    buf[0] = (char)c;
    // How long the UTF-8 sequence is, from its first byte.
    int len = c < 0x80 ? 1 : c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : c >= 0xc0 ? 2 : 1;
    for (int i = 1; i < len; i++) {
        c = fgetc(f);
        if (c == EOF) {
            errno = EILSEQ;
            return WEOF;
        }
        buf[i] = (char)c;
    }
    wchar_t w;
    mbstate_t st = {0};
    if (mbrtowc(&w, buf, (size_t)len, &st) > (size_t)len) {
        errno = EILSEQ;
        return WEOF;
    }
    return (wint_t)w;
}

wint_t getwc(FILE* f) {
    return fgetwc(f);
}

wint_t getwchar(void) {
    return fgetwc(stdin);
}

wint_t fputwc(wchar_t c, FILE* f) {
    char buf[MB_CUR_MAX];
    mbstate_t st = {0};
    size_t k = wcrtomb(buf, c, &st);
    if (k == (size_t)-1) {
        errno = EILSEQ;
        return WEOF;
    }
    return fwrite(buf, 1, k, f) == k ? (wint_t)c : WEOF;
}

wint_t putwc(wchar_t c, FILE* f) {
    return fputwc(c, f);
}

wint_t putwchar(wchar_t c) {
    return fputwc(c, stdout);
}

wint_t ungetwc(wint_t c, FILE* f) {
    // Only an ASCII character can go back (ungetc keeps one byte).
    if (c == WEOF || c >= 0x80) return WEOF;
    return ungetc((int)c, f) == EOF ? WEOF : c;
}

wchar_t* fgetws(wchar_t* buf, int n, FILE* f) {
    if (n <= 0) return NULL;
    int i = 0;
    while (i < n - 1) {
        wint_t c = fgetwc(f);
        if (c == WEOF) break;
        buf[i++] = (wchar_t)c;
        if (c == L'\n') break;
    }
    if (i == 0) return NULL;
    buf[i] = 0;
    return buf;
}

int fputws(const wchar_t* s, FILE* f) {
    for (; *s; s++)
        if (fputwc(*s, f) == WEOF) return -1;
    return 0;
}

int fwide(FILE* f, int mode) {
    (void)f;
    return mode;
}

size_t wcsftime(wchar_t* buf, size_t n, const wchar_t* format, const struct tm* tm) {
    char* f = narrow(format, NULL);
    if (!f || !n) {
        free(f);
        return 0;
    }
    char out[1024];
    size_t len = strftime(out, sizeof out, f, tm);
    free(f);
    if (!len && *format) return 0;
    int r = widen(buf, n, out);
    return r < 0 ? 0 : (size_t)r;
}

// ---- wctype.h's *_l ------------------------------------------------------------------

int iswalnum_l(wint_t c, locale_t l) { (void)l; return iswalnum(c); }
int iswalpha_l(wint_t c, locale_t l) { (void)l; return iswalpha(c); }
int iswblank_l(wint_t c, locale_t l) { (void)l; return iswblank(c); }
int iswcntrl_l(wint_t c, locale_t l) { (void)l; return iswcntrl(c); }
int iswdigit_l(wint_t c, locale_t l) { (void)l; return iswdigit(c); }
int iswgraph_l(wint_t c, locale_t l) { (void)l; return iswgraph(c); }
int iswlower_l(wint_t c, locale_t l) { (void)l; return iswlower(c); }
int iswprint_l(wint_t c, locale_t l) { (void)l; return iswprint(c); }
int iswpunct_l(wint_t c, locale_t l) { (void)l; return iswpunct(c); }
int iswspace_l(wint_t c, locale_t l) { (void)l; return iswspace(c); }
int iswupper_l(wint_t c, locale_t l) { (void)l; return iswupper(c); }
int iswxdigit_l(wint_t c, locale_t l) { (void)l; return iswxdigit(c); }
wint_t towlower_l(wint_t c, locale_t l) { (void)l; return towlower(c); }
wint_t towupper_l(wint_t c, locale_t l) { (void)l; return towupper(c); }
int iswctype_l(wint_t c, wctype_t type, locale_t l) { (void)l; return iswctype(c, type); }
