#ifndef C_STDLIB_H
#define C_STDLIB_H

#include "__kos_c.h"
__KOS_BEGIN_C

// Memory, number parsing, sorting, random numbers, environment variables,
// and ending the program.

__KOS_END_C
#include <stddef.h>
__KOS_BEGIN_C
// sys.h (KOS's own functions: alloc, spawn, fd_*...) comes along, unless
// KOS_STANDARD_HEADERS is defined: software ported from elsewhere may use
// those names itself (ports/otp/kos-clang defines it).
#ifndef KOS_STANDARD_HEADERS
__KOS_END_C
#include "sys.h"
__KOS_BEGIN_C
#endif

// ---- memory ------------------------------------------------------------------
// The standard names for sys.h's alloc functions, from the program's own
// heap: see sys.h's "memory" for how it grows and shrinks. Memory is
// 16-byte aligned.

// size bytes, not zeroed, or NULL if memory ran out.
void* malloc(size_t size) __KOS_NOTHROW;
// Zeroed memory for n things of `size` bytes, or NULL (also if n * size
// overflows).
void* calloc(size_t n, size_t size) __KOS_NOTHROW;
// Resizes an allocation, moving it (and what it held) if need be, and
// returns where it is now; NULL if memory ran out, leaving ptr as it was.
// realloc(NULL, n) is malloc(n); realloc(p, 0) frees p and returns NULL.
// Shrinking keeps the allocation where it is.
void* realloc(void* ptr, size_t size) __KOS_NOTHROW;
// Gives back memory from any of these (or sys.h's alloc functions).
// free(NULL) does nothing.
void free(void* ptr) __KOS_NOTHROW;
// Memory whose address is a multiple of `alignment` (a power of two, at
// least sizeof(void*)), into *out; free() gives it back. Returns 0, EINVAL
// for a bad alignment, or ENOMEM. Up to 16 it comes from the heap; bigger
// alignments come from mmap (whole pages, mapped as they're touched).
// (Embedded Swift and erts allocate through this.)
int posix_memalign(void** out, size_t alignment, size_t size) __KOS_NOTHROW;
// C11's: posix_memalign, returning the memory (or NULL). Alignments below
// sizeof(void*) are raised to it.
void* aligned_alloc(size_t alignment, size_t size) __KOS_NOTHROW;

// ---- multibyte characters (wchar.c) ---------------------------------------------
// KOS's text is UTF-8: a character is 1 to MB_CUR_MAX bytes. Each returns
// -1 (errno EILSEQ) for bytes that aren't UTF-8; see wchar.h for more.

#define MB_CUR_MAX 4
// The length of the character at s (at most n bytes), 0 for the NUL.
int mblen(const char* s, size_t n) __KOS_NOTHROW;
// The character at s into *out, returning its length; wctomb the other way
// (into at least MB_CUR_MAX bytes).
int mbtowc(wchar_t* out, const char* s, size_t n) __KOS_NOTHROW;
int wctomb(char* s, wchar_t c) __KOS_NOTHROW;
// Whole strings: see wchar.h's mbsrtowcs and wcsrtombs.
size_t mbstowcs(wchar_t* to, const char* from, size_t n) __KOS_NOTHROW;
size_t wcstombs(char* to, const wchar_t* from, size_t n) __KOS_NOTHROW;

// ---- ending the program --------------------------------------------------------

#define EXIT_SUCCESS 0
#define EXIT_FAILURE 1

// Ends the program with `status` (0-255) after calling what atexit()
// registered, last first. Output isn't buffered, so there's nothing to
// flush; the kernel closes the program's descriptors, writing its open
// files back to the disk.
__attribute__((noreturn)) void exit(int status) __KOS_NOTHROW;
// Ends it straight away, without the atexit() functions.
__attribute__((noreturn)) void _Exit(int status) __KOS_NOTHROW;
// Ends it as if killed by SIGABRT: exit status 134, without the atexit()
// functions or SIGABRT's handler.
__attribute__((noreturn)) void abort(void) __KOS_NOTHROW;
// Has exit() call f. Up to 32; returns 0, or -1 if they're used up.
int atexit(void (*f)(void)) __KOS_NOTHROW;
// Runs a command line with /bin/sh -c (dash) and waits for it: its
// status as waitpid gives it (WEXITSTATUS), or -1 if the shell couldn't
// start. system(NULL) is 1 if there's a shell.
int system(const char* command) __KOS_NOTHROW;

// ---- numbers -------------------------------------------------------------------

// |x|. (abs(INT_MIN) is INT_MIN, as two's complement makes it.)
int abs(int x) __KOS_NOTHROW;
long labs(long x) __KOS_NOTHROW;
long long llabs(long long x) __KOS_NOTHROW;
// The quotient and remainder of n / d (locale.c).
typedef struct { int quot, rem; } div_t;
typedef struct { long quot, rem; } ldiv_t;
typedef struct { long long quot, rem; } lldiv_t;
div_t div(int n, int d) __KOS_NOTHROW;
ldiv_t ldiv(long n, long d) __KOS_NOTHROW;
lldiv_t lldiv(long long n, long long d) __KOS_NOTHROW;

// quick_exit: ends the program with `status` after calling what
// at_quick_exit registered (last first), but not atexit's (locale.c).
__attribute__((noreturn)) void quick_exit(int status) __KOS_NOTHROW;
int at_quick_exit(void (*f)(void)) __KOS_NOTHROW;

// Parse an integer at the start of s: any spaces, an optional + or -,
// then digits in `base` (2-36; letters are digits from 10, either case).
// base 0 reads 0x... as hex, 0... as octal and the rest as decimal; base
// 16 accepts a 0x too. `end`, if not NULL, is set to just past the number,
// or to s if there wasn't one (the result is then 0). Out-of-range numbers
// aren't detected: they wrap, and errno isn't set to ERANGE.
long strtol(const char* s, char** end, int base) __KOS_NOTHROW;
unsigned long strtoul(const char* s, char** end, int base) __KOS_NOTHROW;
long long strtoll(const char* s, char** end, int base) __KOS_NOTHROW;
unsigned long long strtoull(const char* s, char** end, int base) __KOS_NOTHROW;
// Parse a decimal number at the start of s: any spaces, an optional sign,
// digits with an optional '.', and an optional exponent (e-5); or "inf",
// "infinity" or "nan", in any case. No hex floats. `end` as for strtol.
// The last digit or so of a long mantissa may be off: digits are added up
// in a double as they're read.
double strtod(const char* s, char** end) __KOS_NOTHROW;
// strtod, then made a float / long double (so only double's precision).
float strtof(const char* s, char** end) __KOS_NOTHROW;
long double strtold(const char* s, char** end) __KOS_NOTHROW;
// The same, given a locale (every one is "C": see locale.h; locale.c).
__KOS_END_C
#include "__locale_t.h"
__KOS_BEGIN_C
long strtol_l(const char* s, char** end, int base, locale_t l) __KOS_NOTHROW;
unsigned long strtoul_l(const char* s, char** end, int base, locale_t l) __KOS_NOTHROW;
long long strtoll_l(const char* s, char** end, int base, locale_t l) __KOS_NOTHROW;
unsigned long long strtoull_l(const char* s, char** end, int base, locale_t l) __KOS_NOTHROW;
double strtod_l(const char* s, char** end, locale_t l) __KOS_NOTHROW;
float strtof_l(const char* s, char** end, locale_t l) __KOS_NOTHROW;
long double strtold_l(const char* s, char** end, locale_t l) __KOS_NOTHROW;
// strtol(s, NULL, 10) / strtod(s, NULL): 0 if s doesn't start with one.
int atoi(const char* s) __KOS_NOTHROW;
long atol(const char* s) __KOS_NOTHROW;
double atof(const char* s) __KOS_NOTHROW;

// ---- the environment ---------------------------------------------------------------
// Environment variables. A program starts with its starter's: the
// program that spawned it (or what it gave posix_spawn/execve), or for one
// the shell or desktop starts, PATH=/bin, HOME, USER and LOGNAME. Names
// can't be empty or contain '='.

// "name=value" strings, ending in NULL (unistd.h declares it too).
extern char** environ;

// name's value (owned by the library: don't free or change it), or NULL.
char* getenv(const char* name) __KOS_NOTHROW;
// Sets name to a copy of value (keeping an existing one if !overwrite).
// 0, or -1 with errno EINVAL (bad name) or ENOMEM.
int setenv(const char* name, const char* value, int overwrite) __KOS_NOTHROW;
// Removes name, if it's set. 0, or -1 with errno EINVAL (bad name).
int unsetenv(const char* name) __KOS_NOTHROW;
// Puts string ("name=value") itself in the environment: changing it later
// changes the variable. 0, or -1 with errno EINVAL (no '=') or ENOMEM.
int putenv(char* string) __KOS_NOTHROW;

// The absolute path of the existing file `path`: from the current folder,
// without ".", ".." or doubled slashes (KOS has no links to resolve), into
// `resolved` (PATH_MAX bytes), or into fresh memory if that's NULL (free()
// it). NULL with errno set if there's no such file, it doesn't fit, or
// memory ran out.
char* realpath(const char* path, char* resolved) __KOS_NOTHROW;
// Makes a new file from template (its last six characters XXXXXX, which
// are replaced) and opens it for reading and writing; returns the fd.
int mkstemp(char* template_) __KOS_NOTHROW;
// The system's load averages: KOS doesn't keep them, so -1.
int getloadavg(double loads[], int n) __KOS_NOTHROW;
// The same for a folder; returns template.
char* mkdtemp(char* template_) __KOS_NOTHROW;

// ---- sorting and searching -------------------------------------------------------

// Sorts the n things of `size` bytes at base, by compare(a, b): negative
// if a goes first, 0 if either may, positive if b goes first. Quicksort:
// equal things may end up in either order.
void qsort(void* base, size_t n, size_t size, int (*compare)(const void*, const void*));
// Finds a thing equal to key in an array sorted by compare (which is
// called as compare(key, thing)). Returns it, or NULL; if several are
// equal, any of them.
void* bsearch(const void* key, const void* base, size_t n, size_t size, int (*compare)(const void*, const void*));

// ---- random numbers ---------------------------------------------------------------

// Quick pseudo-random numbers (xorshift64*), 0..RAND_MAX. They start from
// a hardware random seed, so each run differs; srand(n) makes them
// repeatable. Not for keys or passwords: use random_bytes (sys.h) or
// arc4random_buf for those.
#define RAND_MAX 0x7fffffff
int rand(void) __KOS_NOTHROW;
void srand(unsigned int seed) __KOS_NOTHROW;
// A random number in lo..hi, both included (lo if hi <= lo).
int rand_range(int lo, int hi) __KOS_NOTHROW;
// Fills buf with len random bytes from the kernel's generator
// (random_bytes in sys.h), good for keys. Can't fail.
void arc4random_buf(void* buf, size_t len) __KOS_NOTHROW;

__KOS_END_C
#endif //C_STDLIB_H
