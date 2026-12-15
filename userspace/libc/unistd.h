#ifndef C_UNISTD_H
#define C_UNISTD_H

// File descriptors (see fcntl.h for open), folders, and the process.
// Descriptors 0, 1 and 2 are stdin, stdout and stderr: the console, or the
// pipes and files whoever started the program gave it. Calls that fail
// return -1 (NULL for getcwd) and set errno (errno.h); sys.h's fd_* calls
// are the same thing without errno.

#include "sys/types.h"

#define STDIN_FILENO 0
#define STDOUT_FILENO 1
#define STDERR_FILENO 2

// access() modes: whether it's there, and whether this program may read,
// write and run it (anything it may read, it may run).
#define F_OK 0
#define X_OK 1
#define W_OK 2
#define R_OK 4

#ifndef SEEK_SET
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
#endif

// ---- file descriptors ---------------------------------------------------------

// Reads up to n bytes into buf from the descriptor's position. Returns
// how many, 0 at the end of the input, or -1. A file gives what's left of
// it; a pipe waits until there's something (or every writer has closed
// it); the console waits for a typed line (and gives it with its newline;
// Ctrl+D on an empty line is the end), but only for a program started with
// `run`: for any other the console is at its end straight away.
ssize_t read(int fd, void* buf, size_t n);
// Writes n bytes. Returns n, or -1 (EBADF if fd isn't open for writing,
// EPIPE if nothing reads from the pipe any more). A full pipe waits for
// room; a file grows in memory until it's closed (see fcntl.h).
ssize_t write(int fd, const void* buf, size_t n);
// Moves fd's position to offset from the start (SEEK_SET), from where it
// is (SEEK_CUR) or from the end (SEEK_END). Returns the new position, or
// -1 (ESPIPE for a pipe or the console, EINVAL for a negative result).
off_t lseek(int fd, off_t offset, int whence);
// Closes fd. If it was a file's last descriptor and the file changed, it's
// written back to the disk now: -1 (with errno, e.g. ENOSPC) if that
// failed. A pipe's reader sees the end once every write end is closed.
int close(int fd);
// The lowest free descriptor, made a copy of fd: the same file (or pipe),
// sharing its position. Returns it, or -1.
int dup(int fd);
// Makes `to` a copy of fd, closing whatever `to` was first (nothing if
// they're the same). Returns to, or -1.
int dup2(int fd, int to);
// A pipe: fds[0] reads what's written to fds[1]. 0, or -1.
int pipe(int fds[2]);
// 1 if fd is the console, else 0 (with errno ENOTTY).
int isatty(int fd);

// ---- files and folders ---------------------------------------------------------

// Deletes a file (not a folder: EISDIR). 0, or -1.
int unlink(const char* path);
// Removes an empty folder. 0, or -1 (ENOTDIR, ENOTEMPTY...).
int rmdir(const char* path);
// Whether path exists (F_OK) and this program may read (R_OK), write
// (W_OK) or run (X_OK, the same as reading) it; modes combine with |. 0 if
// all of them are allowed, else -1 (ENOENT, or EACCES). Root may do
// anything.
int access(const char* path, int mode);
// Copies this program's current folder into buf (size bytes), NUL-
// terminated. Returns buf, or NULL with errno ERANGE if it doesn't fit.
char* getcwd(char* buf, size_t size);
// Makes path this program's current folder, which relative paths start
// from and programs it starts begin in. 0, or -1 with errno set.
int chdir(const char* path);

// ---- the process ----------------------------------------------------------------

// This program's process id: its task id, as ps shows it (sys.h's
// proc_self).
pid_t getpid(void);

#endif //C_UNISTD_H
