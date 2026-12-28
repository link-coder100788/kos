#ifndef C_STDIO_H
#define C_STDIO_H

#include "__kos_c.h"
__KOS_BEGIN_C

// Formatted output, and FILE streams. (sys.h has whole-file helpers too:
// fs_read_all, fs_write, fs_append.)
//
// The printf family's conversions:
//   %d %i      int, in decimal
//   %u %x %X %o  unsigned int, in decimal, hex (lower / upper case), octal
//   %c         a character
//   %s         a string ("(null)" for NULL); a precision limits its length
//   %p         a pointer, as 0x... ("(nil)" for NULL)
//   %f %F      a double as 123.456000 (precision: places, 6 by default)
//   %e %E      as 1.234560e+02
//   %g %G      precision significant digits (6), as %e for very big or
//              small numbers and %f otherwise, without trailing zeros
//   %%         a %
// Infinity and NaN print as inf and nan (INF, NAN for the upper-case
// conversions). The flags are - (left-align), + (always a sign), space (a
// space where a + would go), 0 (pad with zeros) and # (0x for hex, a
// leading 0 for octal, %g keeps its trailing zeros), then come a width
// and a precision (either may be *, taken from the
// arguments), and the length modifiers hh h l ll z j t. There's no %n and
// no L (long double): an unknown conversion is printed as it is.

__KOS_END_C
#include <stdarg.h>
__KOS_BEGIN_C
__KOS_END_C
#include <stddef.h>
__KOS_BEGIN_C
__KOS_END_C
#include "sys/types.h"
__KOS_BEGIN_C

// ---- formatted output ---------------------------------------------------------
// Each returns the number of bytes it produced.

// To stdout, in blocks of up to 256 bytes (not buffered between calls).
int printf(const char* format, ...) __KOS_NOTHROW __attribute__((format(printf, 1, 2)));
int vprintf(const char* format, va_list args) __KOS_NOTHROW;

// To file descriptor fd (sys.h), e.g. dprintf(STDERR_FD, ...) for errors.
int dprintf(int fd, const char* format, ...) __KOS_NOTHROW __attribute__((format(printf, 2, 3)));
int vdprintf(int fd, const char* format, va_list args) __KOS_NOTHROW;

// Format into buf (at most size bytes, always NUL-terminated if size > 0).
// Returns the length the whole result would have had, so a result >= size
// means it was cut short; snprintf(NULL, 0, ...) measures.
int snprintf(char* buf, size_t size, const char* format, ...) __KOS_NOTHROW __attribute__((format(printf, 3, 4)));
int vsnprintf(char* buf, size_t size, const char* format, va_list args) __KOS_NOTHROW;
// snprintf without a limit: buf must be big enough.
int sprintf(char* buf, const char* format, ...) __KOS_NOTHROW __attribute__((format(printf, 2, 3)));
int vsprintf(char* buf, const char* format, va_list args) __KOS_NOTHROW;

// Formats into fresh memory, NUL-terminated, into *out (free() it).
// Returns the length, or -1 if memory ran out.
int asprintf(char** out, const char* format, ...) __KOS_NOTHROW __attribute__((format(printf, 2, 3)));
int vasprintf(char** out, const char* format, va_list args) __KOS_NOTHROW;

// Writes s and a newline to stdout. Returns 0.
int puts(const char* s) __KOS_NOTHROW;
// Writes the byte c to stdout. Returns c.
int putchar(int c) __KOS_NOTHROW;

// ---- formatted input (scanf.c) ------------------------------------------------
// Read what the format describes, storing into the pointer arguments, and
// return how many were stored: EOF if the input ended before the first
// conversion. Conversions: %d %i %u %x %X %o %p, %f %e %g %a (float*;
// double* with l), %s, %c (width characters, no NUL), %[set] and %[^set],
// %n and %%; with * to read without storing, a width, and the length
// modifiers hh h l ll L z j t. White space in the format skips any amount
// of it in the input.

typedef struct FILE FILE;
int sscanf(const char* s, const char* format, ...) __KOS_NOTHROW __attribute__((format(scanf, 2, 3)));
int vsscanf(const char* s, const char* format, va_list args) __KOS_NOTHROW;
int fscanf(FILE* f, const char* format, ...) __KOS_NOTHROW __attribute__((format(scanf, 2, 3)));
int vfscanf(FILE* f, const char* format, va_list args) __KOS_NOTHROW;
// From stdin.
int scanf(const char* format, ...) __KOS_NOTHROW __attribute__((format(scanf, 1, 2)));
int vscanf(const char* format, va_list args) __KOS_NOTHROW;

// ---- FILE streams -------------------------------------------------------------
// Over the file descriptors of fcntl.h / unistd.h, so an open file is a
// copy in memory, written back by fclose(): see fcntl.h. stdin, stdout and
// stderr are descriptors 0-2 (the console, unless a shell gave the program
// a pipe or a file); fclose() leaves those open.
//
// Streams aren't buffered: each write goes straight to the descriptor, so
// output never needs flushing, and printf and fprintf(stdout) can be mixed
// freely. Functions that fail set errno (see errno.h). (FILE is declared
// with scanf, above.)

extern FILE* stdin;
extern FILE* stdout;
extern FILE* stderr;

#define EOF (-1)
#define BUFSIZ 4096
#define FILENAME_MAX 4096
#define FOPEN_MAX 64
#define L_tmpnam 32
#define TMP_MAX 10000
// setvbuf() modes. Streams aren't buffered, so there's nothing to set.
#define _IOFBF 0
#define _IOLBF 1
#define _IONBF 2
#ifndef SEEK_SET
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
#endif

// Opens a file. mode: "r" (read; it must exist), "w" (write; made empty,
// or created), or "a" (write at the end; created if need be), each maybe
// with "+" (read and write too) and "b" (ignored: no text/binary
// difference). Returns the stream, or NULL (errno says why: ENOENT,
// EACCES, EISDIR, EINVAL for a bad mode...).
FILE* fopen(const char* path, const char* mode) __KOS_NOTHROW;
// A stream over an open file descriptor; fclose() closes that too. The
// mode isn't checked against how fd was opened. NULL if memory ran out.
FILE* fdopen(int fd, const char* mode) __KOS_NOTHROW;
// Runs `command` with /bin/sh -c, with its stdout (mode "r") or stdin
// ("w") a pipe to the stream returned. pclose closes it, waits for the
// command and returns its status as waitpid gives it.
FILE* popen(const char* command, const char* mode) __KOS_NOTHROW;
int pclose(FILE* f) __KOS_NOTHROW;
// Closes the stream and its descriptor, which writes the file back if it
// changed. 0, or EOF if that failed. stdin, stdout and stderr stay open.
int fclose(FILE* f) __KOS_NOTHROW;
// Closes f's file and opens `path` in its place, on the same descriptor
// (so freopen(..., stdin) makes descriptor 0 the file). With path NULL,
// only clears f's end-of-file and error flags: KOS can't change a mode.
// Returns f, or NULL.
FILE* freopen(const char* path, const char* mode, FILE* f) __KOS_NOTHROW;
// A new empty file in /tmp, open for reading and writing. Unlike on Unix
// it isn't removed when closed (KOS can't remove an open file); remove()
// it yourself if it matters. NULL if it can't be made.
FILE* tmpfile(void) __KOS_NOTHROW;
// A name in /tmp that no file has yet (making /tmp if need be): into buf
// (L_tmpnam bytes), or a static buffer if that's NULL. Returns the name.
char* tmpnam(char* buf) __KOS_NOTHROW;
// Accepted and ignored: streams aren't buffered. setvbuf returns 0.
int setvbuf(FILE* f, char* buf, int mode, size_t size) __KOS_NOTHROW;
void setbuf(FILE* f, char* buf) __KOS_NOTHROW;
// Nothing waits in a buffer, so there's nothing to do. Returns 0.
int fflush(FILE* f) __KOS_NOTHROW;

// Reads up to n things of `size` bytes into buf. Returns how many whole
// things it read: fewer than n at the end of the input (feof) or on an
// error (ferror). On the console, waits for typed lines as needed.
size_t fread(void* buf, size_t size, size_t n, FILE* f) __KOS_NOTHROW;
// Writes n things of `size` bytes. Returns n, or 0 if the write failed
// (ferror is then set): it's all or nothing.
size_t fwrite(const void* buf, size_t size, size_t n, FILE* f) __KOS_NOTHROW;
// The next byte, as an unsigned char's value, or EOF at the end or on an
// error.
int fgetc(FILE* f) __KOS_NOTHROW;
// getc is fgetc (a function, for C++'s <cstdio>, and a macro).
int getc(FILE* f) __KOS_NOTHROW;
#define getc fgetc
// fgetc(stdin).
int getchar(void) __KOS_NOTHROW;
// Puts c back, for the next read to return, and clears end-of-file. One
// at a time: returns c, or EOF if one is already waiting (or c is EOF).
int ungetc(int c, FILE* f) __KOS_NOTHROW;
// Reads a line (keeping its newline) into buf, at most size - 1 bytes,
// NUL-terminated. Returns buf, or NULL if there was nothing left to read.
char* fgets(char* buf, int size, FILE* f) __KOS_NOTHROW;
// Writes the byte c. Returns it, or EOF.
int fputc(int c, FILE* f) __KOS_NOTHROW;
int putc(int c, FILE* f) __KOS_NOTHROW;
#define putc fputc
// Writes s (without a newline, unlike puts). 0, or EOF.
int fputs(const char* s, FILE* f) __KOS_NOTHROW;
// printf into a stream. Returns the bytes written, or -1.
int fprintf(FILE* f, const char* format, ...) __KOS_NOTHROW __attribute__((format(printf, 2, 3)));
int vfprintf(FILE* f, const char* format, va_list args) __KOS_NOTHROW;

// Moves a file's position (whence SEEK_SET, SEEK_CUR or SEEK_END), drops
// a byte ungetc put back, and clears end-of-file. 0, or -1 (ESPIPE on a
// pipe or the console).
int fseek(FILE* f, long offset, int whence) __KOS_NOTHROW;
// The position, or -1.
long ftell(FILE* f) __KOS_NOTHROW;
// fseek and ftell with off_t offsets (the same: off_t is 64 bits).
int fseeko(FILE* f, off_t offset, int whence) __KOS_NOTHROW;
// Reads a line (up to and with the delimiter, or '\n' for getline) into
// *line, growing it (malloc'd) as needed: its length, or -1 at the end.
ssize_t getdelim(char** line, size_t* size, int delim, FILE* f) __KOS_NOTHROW;
ssize_t getline(char** line, size_t* size, FILE* f) __KOS_NOTHROW;
// Holds a stream for a sequence of calls from one thread (the library's
// one lock, which nests).
void flockfile(FILE* f) __KOS_NOTHROW;
void funlockfile(FILE* f) __KOS_NOTHROW;
int ftrylockfile(FILE* f) __KOS_NOTHROW;
off_t ftello(FILE* f) __KOS_NOTHROW;
// fseek(f, 0, SEEK_SET), and clears the error flag too.
void rewind(FILE* f) __KOS_NOTHROW;
// Whether a read hit the end / anything failed (nonzero if so); clearerr
// forgets both.
int feof(FILE* f) __KOS_NOTHROW;
int ferror(FILE* f) __KOS_NOTHROW;
void clearerr(FILE* f) __KOS_NOTHROW;
// Prints s, ": " and strerror(errno) and a newline to stderr (only the
// error if s is NULL or "").
void perror(const char* s) __KOS_NOTHROW;
// The stream's file descriptor.
int fileno(FILE* f) __KOS_NOTHROW;

// Deletes a file, or an empty folder. 0, or -1 with errno set.
int remove(const char* path) __KOS_NOTHROW;
// Moves or renames `from` to `to`, replacing a file (or an empty folder,
// for a folder) already there. 0, or -1 with errno set.
int rename(const char* from, const char* to) __KOS_NOTHROW;

__KOS_END_C
#endif //C_STDIO_H
