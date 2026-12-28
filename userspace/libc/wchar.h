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
size_t wcslen(const wchar_t* s);
int wcscmp(const wchar_t* a, const wchar_t* b);
wchar_t* wcscpy(wchar_t* to, const wchar_t* from);
wchar_t* wcschr(const wchar_t* s, wchar_t c);

// How many columns character c takes on a terminal: 0 for combining marks
// and the NUL, 2 for wide East Asian characters and emoji, 1 for others,
// and -1 for control characters. wcswidth adds them up for the first n
// characters of s (-1 if any is a control character).
int wcwidth(wchar_t c);
int wcswidth(const wchar_t* s, size_t n);

// One character from the UTF-8 at s (at most n bytes) into *out (if not
// NULL). Returns how many bytes it took, 0 for the NUL, (size_t)-1 (errno
// EILSEQ) for bytes that aren't UTF-8, and (size_t)-2 if the n bytes end
// partway through a character. The state is unused.
size_t mbrtowc(wchar_t* out, const char* s, size_t n, mbstate_t* state);
// Writes c as UTF-8 into s (MB_CUR_MAX = 4 bytes at most). Returns how
// many bytes, or (size_t)-1 (errno EILSEQ) if c isn't a character.
size_t wcrtomb(char* s, wchar_t c, mbstate_t* state);
// The length of the character at s, from mbrtowc.
size_t mbrlen(const char* s, size_t n, mbstate_t* state);
// Whether the state is at a character boundary (always, for UTF-8).
int mbsinit(const mbstate_t* state);

// Whole strings: UTF-8 to wide (at most n wide characters into `to`, NUL
// included if it fits), and back (at most n bytes). Each returns how many
// it wrote, not counting the NUL, or (size_t)-1 (EILSEQ). A NULL `to`
// just counts.
size_t mbsrtowcs(wchar_t* to, const char** from, size_t n, mbstate_t* state);
size_t wcsrtombs(char* to, const wchar_t** from, size_t n, mbstate_t* state);

// A single byte as a wide character, if it is one by itself (ASCII); WEOF
// otherwise. wctob the other way (EOF if c isn't one byte in UTF-8).
wint_t btowc(int c);
int wctob(wint_t c);

__KOS_END_C
#endif //C_WCHAR_H
