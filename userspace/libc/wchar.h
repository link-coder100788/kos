#ifndef C_WCHAR_H
#define C_WCHAR_H

#include "__kos_c.h"
__KOS_BEGIN_C

// Wide characters (wchar.c). KOS's text is UTF-8 (langinfo.h's CODESET),
// so the multibyte functions convert between UTF-8 and wchar_t, which
// holds one Unicode code point.

__KOS_END_C
#include <stddef.h>
__KOS_BEGIN_C
__KOS_END_C
#include <stdarg.h>
__KOS_BEGIN_C

#ifndef __WINT_TYPE__
#define __WINT_TYPE__ int
#endif
typedef __WINT_TYPE__ wint_t;

#ifndef WEOF
#define WEOF ((wint_t)-1)
#endif

// The conversion state between calls. UTF-8 needs none between whole
// characters, so it's only ever all zeros here.
typedef struct {
    unsigned int pending;
} mbstate_t;

// The number of wide characters before the first L'\0'.
size_t wcslen(const wchar_t* s) __KOS_NOTHROW;
int wcscmp(const wchar_t* a, const wchar_t* b) __KOS_NOTHROW;
wchar_t* wcscpy(wchar_t* to, const wchar_t* from) __KOS_NOTHROW;
wchar_t* wcschr(const wchar_t* s, wchar_t c) __KOS_NOTHROW;

// How many columns character c takes on a terminal: 0 for combining marks
// and the NUL, 2 for wide East Asian characters and emoji, 1 for others,
// and -1 for control characters. wcswidth adds them up for the first n
// characters of s (-1 if any is a control character).
int wcwidth(wchar_t c) __KOS_NOTHROW;
int wcswidth(const wchar_t* s, size_t n) __KOS_NOTHROW;

// One character from the UTF-8 at s (at most n bytes) into *out (if not
// NULL). Returns how many bytes it took, 0 for the NUL, (size_t)-1 (errno
// EILSEQ) for bytes that aren't UTF-8, and (size_t)-2 if the n bytes end
// partway through a character. The state is unused.
size_t mbrtowc(wchar_t* out, const char* s, size_t n, mbstate_t* state) __KOS_NOTHROW;
// Writes c as UTF-8 into s (MB_CUR_MAX = 4 bytes at most). Returns how
// many bytes, or (size_t)-1 (errno EILSEQ) if c isn't a character.
size_t wcrtomb(char* s, wchar_t c, mbstate_t* state) __KOS_NOTHROW;
// The length of the character at s, from mbrtowc.
size_t mbrlen(const char* s, size_t n, mbstate_t* state) __KOS_NOTHROW;
// Whether the state is at a character boundary (always, for UTF-8).
int mbsinit(const mbstate_t* state) __KOS_NOTHROW;

// Whole strings: UTF-8 to wide (at most n wide characters into `to`, NUL
// included if it fits), and back (at most n bytes). Each returns how many
// it wrote, not counting the NUL, or (size_t)-1 (EILSEQ). A NULL `to`
// just counts.
size_t mbsrtowcs(wchar_t* to, const char** from, size_t n, mbstate_t* state) __KOS_NOTHROW;
size_t wcsrtombs(char* to, const wchar_t** from, size_t n, mbstate_t* state) __KOS_NOTHROW;

// A single byte as a wide character, if it is one by itself (ASCII); WEOF
// otherwise. wctob the other way (EOF if c isn't one byte in UTF-8).
wint_t btowc(int c) __KOS_NOTHROW;
int wctob(wint_t c) __KOS_NOTHROW;
// mbsrtowcs / wcsrtombs reading at most nms bytes / nwc wide characters.
size_t mbsnrtowcs(wchar_t* to, const char** from, size_t nms, size_t n, mbstate_t* state) __KOS_NOTHROW;
size_t wcsnrtombs(char* to, const wchar_t** from, size_t nwc, size_t n, mbstate_t* state) __KOS_NOTHROW;

// ---- strings (wide.c) ----------------------------------------------------------
// As string.h's, a wide character at a time. wcscoll orders as wcscmp
// ("C" locale) and wcsxfrm copies.
size_t wcsnlen(const wchar_t* s, size_t max) __KOS_NOTHROW;
int wcsncmp(const wchar_t* a, const wchar_t* b, size_t n) __KOS_NOTHROW;
int wcscasecmp(const wchar_t* a, const wchar_t* b) __KOS_NOTHROW;
wchar_t* wcsncpy(wchar_t* to, const wchar_t* from, size_t n) __KOS_NOTHROW;
wchar_t* wcscat(wchar_t* to, const wchar_t* from) __KOS_NOTHROW;
wchar_t* wcsncat(wchar_t* to, const wchar_t* from, size_t n) __KOS_NOTHROW;
wchar_t* wcsrchr(const wchar_t* s, wchar_t c) __KOS_NOTHROW;
wchar_t* wcsstr(const wchar_t* hay, const wchar_t* needle) __KOS_NOTHROW;
wchar_t* wcspbrk(const wchar_t* s, const wchar_t* set) __KOS_NOTHROW;
size_t wcsspn(const wchar_t* s, const wchar_t* set) __KOS_NOTHROW;
size_t wcscspn(const wchar_t* s, const wchar_t* set) __KOS_NOTHROW;
wchar_t* wcstok(wchar_t* s, const wchar_t* delim, wchar_t** save) __KOS_NOTHROW;
wchar_t* wcsdup(const wchar_t* s) __KOS_NOTHROW;
int wcscoll(const wchar_t* a, const wchar_t* b) __KOS_NOTHROW;
size_t wcsxfrm(wchar_t* to, const wchar_t* from, size_t n) __KOS_NOTHROW;
wchar_t* wmemchr(const wchar_t* s, wchar_t c, size_t n) __KOS_NOTHROW;
int wmemcmp(const wchar_t* a, const wchar_t* b, size_t n) __KOS_NOTHROW;
wchar_t* wmemcpy(wchar_t* to, const wchar_t* from, size_t n) __KOS_NOTHROW;
wchar_t* wmemmove(wchar_t* to, const wchar_t* from, size_t n) __KOS_NOTHROW;
wchar_t* wmemset(wchar_t* s, wchar_t c, size_t n) __KOS_NOTHROW;

// ---- numbers -------------------------------------------------------------------
// As stdlib.h's strtol..., reading wide characters (only ASCII digits,
// signs and letters count, as in the "C" locale).
long wcstol(const wchar_t* s, wchar_t** end, int base) __KOS_NOTHROW;
long long wcstoll(const wchar_t* s, wchar_t** end, int base) __KOS_NOTHROW;
unsigned long wcstoul(const wchar_t* s, wchar_t** end, int base) __KOS_NOTHROW;
unsigned long long wcstoull(const wchar_t* s, wchar_t** end, int base) __KOS_NOTHROW;
double wcstod(const wchar_t* s, wchar_t** end) __KOS_NOTHROW;
float wcstof(const wchar_t* s, wchar_t** end) __KOS_NOTHROW;
long double wcstold(const wchar_t* s, wchar_t** end) __KOS_NOTHROW;

// ---- formatting and wide I/O ---------------------------------------------------
// The printf and scanf families for wide strings: the format is wide, and
// %s / %c take char strings, %ls / %lc wide ones. Streams are UTF-8
// underneath: fputwc writes a character's UTF-8, fgetwc reads one.
// fwide says every stream is wide-capable (it returns mode).
__KOS_END_C
#include "stdio.h"
#include "time.h"
__KOS_BEGIN_C
int swprintf(wchar_t* buf, size_t n, const wchar_t* format, ...) __KOS_NOTHROW;
int vswprintf(wchar_t* buf, size_t n, const wchar_t* format, va_list args) __KOS_NOTHROW;
int wprintf(const wchar_t* format, ...) __KOS_NOTHROW;
int vwprintf(const wchar_t* format, va_list args) __KOS_NOTHROW;
int fwprintf(FILE* f, const wchar_t* format, ...) __KOS_NOTHROW;
int vfwprintf(FILE* f, const wchar_t* format, va_list args) __KOS_NOTHROW;
int swscanf(const wchar_t* s, const wchar_t* format, ...) __KOS_NOTHROW;
int vswscanf(const wchar_t* s, const wchar_t* format, va_list args) __KOS_NOTHROW;
int wscanf(const wchar_t* format, ...) __KOS_NOTHROW;
int vwscanf(const wchar_t* format, va_list args) __KOS_NOTHROW;
int fwscanf(FILE* f, const wchar_t* format, ...) __KOS_NOTHROW;
int vfwscanf(FILE* f, const wchar_t* format, va_list args) __KOS_NOTHROW;
wint_t fgetwc(FILE* f) __KOS_NOTHROW;
wint_t getwc(FILE* f) __KOS_NOTHROW;
wint_t getwchar(void) __KOS_NOTHROW;
wint_t fputwc(wchar_t c, FILE* f) __KOS_NOTHROW;
wint_t putwc(wchar_t c, FILE* f) __KOS_NOTHROW;
wint_t putwchar(wchar_t c) __KOS_NOTHROW;
wint_t ungetwc(wint_t c, FILE* f) __KOS_NOTHROW;
wchar_t* fgetws(wchar_t* buf, int n, FILE* f) __KOS_NOTHROW;
int fputws(const wchar_t* s, FILE* f) __KOS_NOTHROW;
int fwide(FILE* f, int mode) __KOS_NOTHROW;
// strftime, with a wide format and result.
size_t wcsftime(wchar_t* buf, size_t n, const wchar_t* format, const struct tm* tm) __KOS_NOTHROW;

// The same, given a locale (every one is "C": see locale.h).
#include "__locale_t.h"
int wcscoll_l(const wchar_t* a, const wchar_t* b, locale_t l) __KOS_NOTHROW;
size_t wcsxfrm_l(wchar_t* to, const wchar_t* from, size_t n, locale_t l) __KOS_NOTHROW;

__KOS_END_C
#endif //C_WCHAR_H
