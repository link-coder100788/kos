#ifndef C_STRING_H
#define C_STRING_H

#include "__kos_c.h"
__KOS_BEGIN_C

// The usual C string and memory functions. Strings are NUL-terminated;
// comparisons are by unsigned byte value (KOS has only the "C" locale).
// None of these allocate except strdup and strndup, and none set errno.

__KOS_END_C
#include <stddef.h>
__KOS_BEGIN_C

// ---- memory ------------------------------------------------------------------

// Copies n bytes from src to dst, which mustn't overlap (memmove if they
// might). Returns dst.
void* memcpy(void* dst, const void* src, size_t n);
// Like memcpy, but the two may overlap. Returns dst.
void* memmove(void* dst, const void* src, size_t n);
// Sets n bytes at dst to the byte c. Returns dst.
void* memset(void* dst, int c, size_t n);
// Compares n bytes: negative if a's first differing byte is smaller, 0 if
// they're all the same, positive if a's is bigger. Not constant-time: use
// crypto_equal (crypto.h) for secrets.
int memcmp(const void* a, const void* b, size_t n);
// The first byte c in the n bytes at s, or NULL.
void* memchr(const void* s, int c, size_t n);

// ---- length and copying -------------------------------------------------------

// The number of bytes before the NUL.
size_t strlen(const char* s);
// strlen, but looks at no more than max bytes (and returns max if there's
// no NUL in them).
size_t strnlen(const char* s, size_t max);
// Copies src, NUL and all, into dst, which must be big enough. Returns dst.
char* strcpy(char* dst, const char* src);
// Copies at most n bytes, padding with NULs; doesn't NUL-terminate if src
// is n bytes or longer. Returns dst. (strlcpy is usually what you want.)
char* strncpy(char* dst, const char* src, size_t n);
// strncpy, returning where the copy ends (its first NUL, or dst + n).
char* stpncpy(char* dst, const char* src, size_t n);
// Copies src into a buffer of `size` bytes, always NUL-terminating it
// (unless size is 0). Returns strlen(src), so a result >= size means it
// was cut short.
size_t strlcpy(char* dst, const char* src, size_t size);
// Adds src to the end of dst, which must have room. Returns dst.
char* strcat(char* dst, const char* src);
// Adds at most n bytes of src to the end of dst, then a NUL (so dst needs
// room for n + 1 more). Returns dst.
char* strncat(char* dst, const char* src, size_t n);

// A copy in fresh memory (free() it), or NULL if memory ran out.
char* strdup(const char* s);
// A copy of at most n bytes of s, NUL-terminated, in fresh memory; or NULL.
char* strndup(const char* s, size_t n);

// ---- comparing ---------------------------------------------------------------

// Negative, 0 or positive as a sorts before, the same as, or after b.
int strcmp(const char* a, const char* b);
// strcmp of at most the first n bytes.
int strncmp(const char* a, const char* b, size_t n);
// strcmp / strncmp ignoring the case of ASCII letters.
int strcasecmp(const char* a, const char* b);
int strncasecmp(const char* a, const char* b, size_t n);
// strcmp: KOS has only the "C" locale.
int strcoll(const char* a, const char* b);
// Transforms `from` so strcmp of the results orders as strcoll would:
// in the "C" locale, a copy (at most n bytes). Returns its length.
size_t strxfrm(char* to, const char* from, size_t n);
// The same, given a locale (every one is "C": see locale.h; locale.c).
__KOS_END_C
#include "__locale_t.h"
__KOS_BEGIN_C
int strcoll_l(const char* a, const char* b, locale_t l);
size_t strxfrm_l(char* to, const char* from, size_t n, locale_t l);
// strerror's text for e into buf (POSIX's version: 0, or ERANGE if it
// didn't fit).
int strerror_r(int e, char* buf, size_t n);

// ---- searching ---------------------------------------------------------------

// The first / last c in s (c may be '\0', to find the end), or NULL.
char* strchr(const char* s, int c);
char* strrchr(const char* s, int c);
// The first place needle appears in haystack (haystack itself if needle
// is ""), or NULL.
char* strstr(const char* haystack, const char* needle);
// strstr, ignoring the case of ASCII letters.
char* strcasestr(const char* haystack, const char* needle);
// How many bytes at the start of s are all in `accept`.
size_t strspn(const char* s, const char* accept);
// How many bytes at the start of s are all not in `reject`.
size_t strcspn(const char* s, const char* reject);
// The first byte of s that's in `accept`, or NULL.
char* strpbrk(const char* s, const char* accept);

// Splits a string into tokens separated by any of the bytes in `delim`,
// writing NULs into it: pass the string the first time, then NULL to get
// each next token. Returns the token, or NULL when there are no more.
// Empty tokens are skipped ("a,,b" gives "a" and "b"). strtok_r keeps its
// place in *save, so two splits can go on at once; strtok keeps it in a
// static.
char* strtok_r(char* s, const char* delim, char** save);
char* strtok(char* s, const char* delim);

// ---- other -------------------------------------------------------------------

// What an errno value (errno.h) means, in words: "no such file or
// directory". The string is constant; "unknown error" for numbers it
// doesn't know.
char* strerror(int e);
// memset(dst, 0, n). (strings.h, BSD's name for this header, includes it.)
void bzero(void* dst, size_t n);

__KOS_END_C
#endif //C_STRING_H
