#ifndef C_STDLIB_H
#define C_STDLIB_H

// Memory, number parsing, sorting, random numbers, environment variables,
// and ending the program.

#include <stddef.h>
// sys.h (KOS's own functions: alloc, spawn, fd_*...) comes along, unless
// KOS_STANDARD_HEADERS is defined: software ported from elsewhere may use
// those names itself (ports/otp/kos-clang defines it).
#ifndef KOS_STANDARD_HEADERS
#include "sys.h"
#endif

// ---- memory ------------------------------------------------------------------
// The standard names for sys.h's alloc functions, from the program's own
// heap: see sys.h's "memory" for how it grows and shrinks. Memory is
// 16-byte aligned.

// size bytes, not zeroed, or NULL if memory ran out.
void* malloc(size_t size);
// Zeroed memory for n things of `size` bytes, or NULL (also if n * size
// overflows).
void* calloc(size_t n, size_t size);
// Resizes an allocation, moving it (and what it held) if need be, and
// returns where it is now; NULL if memory ran out, leaving ptr as it was.
// realloc(NULL, n) is malloc(n); realloc(p, 0) frees p and returns NULL.
// Shrinking keeps the allocation where it is.
void* realloc(void* ptr, size_t size);
// Gives back memory from any of these (or sys.h's alloc functions).
// free(NULL) does nothing.
void free(void* ptr);
// Memory whose address is a multiple of `alignment` (a power of two, at
// least sizeof(void*)), into *out; free() gives it back. Returns 0, EINVAL
// for a bad alignment, or ENOMEM. The heap only hands out 16-byte-aligned
// memory, and free() needs the address the heap gave, so alignments above
// 16 are EINVAL. (Embedded Swift allocates through this.)
int posix_memalign(void** out, size_t alignment, size_t size);
// C11's: posix_memalign, returning the memory (or NULL). Alignments below
// sizeof(void*) are raised to it.
void* aligned_alloc(size_t alignment, size_t size);

// ---- multibyte characters (wchar.c) ---------------------------------------------
// KOS's text is UTF-8: a character is 1 to MB_CUR_MAX bytes. Each returns
// -1 (errno EILSEQ) for bytes that aren't UTF-8; see wchar.h for more.

#define MB_CUR_MAX 4
// The length of the character at s (at most n bytes), 0 for the NUL.
int mblen(const char* s, size_t n);
// The character at s into *out, returning its length; wctomb the other way
// (into at least MB_CUR_MAX bytes).
int mbtowc(wchar_t* out, const char* s, size_t n);
int wctomb(char* s, wchar_t c);
// Whole strings: see wchar.h's mbsrtowcs and wcsrtombs.
size_t mbstowcs(wchar_t* to, const char* from, size_t n);
size_t wcstombs(char* to, const wchar_t* from, size_t n);

// ---- ending the program --------------------------------------------------------

#define EXIT_SUCCESS 0
#define EXIT_FAILURE 1

// Ends the program with `status` (0-255) after calling what atexit()
// registered, last first. Output isn't buffered, so there's nothing to
// flush; the kernel closes the program's descriptors, writing its open
// files back to the disk.
__attribute__((noreturn)) void exit(int status);
// Ends it straight away, without the atexit() functions.
__attribute__((noreturn)) void _Exit(int status);
// Ends it as if killed by SIGABRT: exit status 134, without the atexit()
// functions or SIGABRT's handler.
__attribute__((noreturn)) void abort(void);
// Has exit() call f. Up to 32; returns 0, or -1 if they're used up.
int atexit(void (*f)(void));
// Would run a command line with a shell, but KOS has none that can run
// one without a window yet: system(NULL) is 0 (no shell), and anything
// else is -1 with errno ENOSYS. To run a program, see spawn and
// run_program in sys.h.
int system(const char* command);

// ---- numbers -------------------------------------------------------------------

// |x|. (abs(INT_MIN) is INT_MIN, as two's complement makes it.)
int abs(int x);
long labs(long x);
long long llabs(long long x);

// Parse an integer at the start of s: any spaces, an optional + or -,
// then digits in `base` (2-36; letters are digits from 10, either case).
// base 0 reads 0x... as hex, 0... as octal and the rest as decimal; base
// 16 accepts a 0x too. `end`, if not NULL, is set to just past the number,
// or to s if there wasn't one (the result is then 0). Out-of-range numbers
// aren't detected: they wrap, and errno isn't set to ERANGE.
long strtol(const char* s, char** end, int base);
unsigned long strtoul(const char* s, char** end, int base);
long long strtoll(const char* s, char** end, int base);
unsigned long long strtoull(const char* s, char** end, int base);
// Parse a decimal number at the start of s: any spaces, an optional sign,
// digits with an optional '.', and an optional exponent (e-5); or "inf",
// "infinity" or "nan", in any case. No hex floats. `end` as for strtol.
// The last digit or so of a long mantissa may be off: digits are added up
// in a double as they're read.
double strtod(const char* s, char** end);
// strtod, then made a float / long double (so only double's precision).
float strtof(const char* s, char** end);
long double strtold(const char* s, char** end);
// strtol(s, NULL, 10) / strtod(s, NULL): 0 if s doesn't start with one.
int atoi(const char* s);
long atol(const char* s);
double atof(const char* s);

// ---- the environment ---------------------------------------------------------------
// Environment variables. A program starts with its starter's: the
// program that spawned it (or what it gave posix_spawn/execve), or for one
// the shell or desktop starts, PATH=/bin, HOME, USER and LOGNAME. Names
// can't be empty or contain '='.

// "name=value" strings, ending in NULL (unistd.h declares it too).
extern char** environ;

// name's value (owned by the library: don't free or change it), or NULL.
char* getenv(const char* name);
// Sets name to a copy of value (keeping an existing one if !overwrite).
// 0, or -1 with errno EINVAL (bad name) or ENOMEM.
int setenv(const char* name, const char* value, int overwrite);
// Removes name, if it's set. 0, or -1 with errno EINVAL (bad name).
int unsetenv(const char* name);
// Puts string ("name=value") itself in the environment: changing it later
// changes the variable. 0, or -1 with errno EINVAL (no '=') or ENOMEM.
int putenv(char* string);

// KOS paths have no links to resolve, so this copies `path` as it is (not
// made absolute) into `resolved` (PATH_MAX bytes), or into fresh memory if
// that's NULL (free() it). NULL if it doesn't fit, or memory ran out.
char* realpath(const char* path, char* resolved);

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
int rand(void);
void srand(unsigned int seed);
// A random number in lo..hi, both included (lo if hi <= lo).
int rand_range(int lo, int hi);
// Fills buf with len random bytes from the kernel's generator
// (random_bytes in sys.h), good for keys. Can't fail.
void arc4random_buf(void* buf, size_t len);

#endif //C_STDLIB_H
