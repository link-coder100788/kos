#ifndef C_STDLIB_H
#define C_STDLIB_H

// Memory, number parsing, sorting, random numbers, and ending the
// program.

#include <stddef.h>
#include "sys.h"

// The standard names for sys.h's alloc functions. free() is in sys.h.
void* malloc(size_t size);
// Zeroed memory for n things of `size` bytes, or NULL (also if n * size
// overflows).
void* calloc(size_t n, size_t size);
// Resizes an allocation, moving it if need be. realloc(NULL, n) is
// malloc(n); realloc(p, 0) frees p and returns NULL.
void* realloc(void* ptr, size_t size);
// Memory whose address is a multiple of `alignment` (a power of two, at
// least sizeof(void*)), into *out; free() gives it back. Returns 0, EINVAL
// for a bad alignment, or ENOMEM. The heap only hands out 16-byte-aligned
// memory, and free() needs the address the heap gave, so alignments above
// 16 are EINVAL. (Embedded Swift allocates through this.)
int posix_memalign(void** out, size_t alignment, size_t size);
// C11's: posix_memalign, returning the memory (or NULL).
void* aligned_alloc(size_t alignment, size_t size);
// Fills buf with len random bytes from the hardware (random_bytes in
// sys.h). Can't fail.
void arc4random_buf(void* buf, size_t len);

#define EXIT_SUCCESS 0
#define EXIT_FAILURE 1

// Ends the program with `status` after calling what atexit() registered,
// last first.
__attribute__((noreturn)) void exit(int status);
// Ends it straight away, without the atexit() functions.
__attribute__((noreturn)) void _Exit(int status);
// Ends it as if killed by SIGABRT: exit status 134.
__attribute__((noreturn)) void abort(void);
// Has exit() call f. Up to 32; returns 0, or -1 if they're used up.
int atexit(void (*f)(void));
// Would run a command line with a shell, but KOS has none that can run
// one without a window yet: system(NULL) is 0 (no shell), and anything
// else is -1 with errno ENOSYS.
int system(const char* command);

int abs(int x);
long labs(long x);
long long llabs(long long x);

// Parse a number at the start of s, after any spaces. `end`, if not NULL,
// is set to just past it. base 0 accepts 0x... (hex) and 0... (octal).
long strtol(const char* s, char** end, int base);
unsigned long strtoul(const char* s, char** end, int base);
long long strtoll(const char* s, char** end, int base);
unsigned long long strtoull(const char* s, char** end, int base);
double strtod(const char* s, char** end);
// strtod, then made a float / long double (so only double's precision).
float strtof(const char* s, char** end);
long double strtold(const char* s, char** end);
int atoi(const char* s);
long atol(const char* s);
double atof(const char* s);

// Environment variables. KOS doesn't pass any to a program, so it starts
// with none; these are the ones it set itself.
char* getenv(const char* name);
// Sets name to value (keeping an existing one if !overwrite). 0, or -1
// with errno EINVAL (bad name) or ENOMEM.
int setenv(const char* name, const char* value, int overwrite);
int unsetenv(const char* name);
// KOS paths have no links to resolve, so this copies `path` into
// `resolved` (PATH_MAX bytes), or into fresh memory if that's NULL.
char* realpath(const char* path, char* resolved);

// Sorts n things of `size` bytes with compare (negative, 0, positive).
void qsort(void* base, size_t n, size_t size, int (*compare)(const void*, const void*));
// Finds key in a sorted array, or returns NULL.
void* bsearch(const void* key, const void* base, size_t n, size_t size, int (*compare)(const void*, const void*));

// Quick pseudo-random numbers, 0..RAND_MAX. They start from a hardware
// random seed, so each run differs; srand(n) makes them repeatable.
#define RAND_MAX 0x7fffffff
int rand(void);
void srand(unsigned int seed);
// A random number in lo..hi, both included.
int rand_range(int lo, int hi);

#endif //C_STDLIB_H
