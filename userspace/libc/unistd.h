#ifndef C_UNISTD_H
#define C_UNISTD_H

#include "__kos_c.h"
__KOS_BEGIN_C

// File descriptors (see fcntl.h for open), folders, and the process.
// Descriptors 0, 1 and 2 are stdin, stdout and stderr: the console, or the
// pipes and files whoever started the program gave it. Calls that fail
// return -1 (NULL for getcwd) and set errno (errno.h); sys.h's fd_* calls
// are the same thing without errno.

__KOS_END_C
#include "sys/types.h"
__KOS_BEGIN_C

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
// The id of the program that started this one, or 0 if the shell or the
// desktop did.
pid_t getppid(void);
// Ends the program now, without atexit handlers or flushing stdio.
__attribute__((noreturn)) void _exit(int status);

// The environment: "NAME=value" strings, ending in NULL (stdlib.h).
extern char** environ;

// ---- more of the process (posix.c) ----------------------------------------------

// Sleeps for s seconds / us microseconds (rounded up to the scheduler's
// 10 ms tick). A handled signal ends it early: sleep returns the seconds
// left, usleep -1 with EINTR.
unsigned int sleep(unsigned int s);
int usleep(useconds_t us);
// Waits for a handled signal: -1 with EINTR once its handler has run.
int pause(void);
// Sends SIGALRM in s seconds (0: cancels it). Returns the seconds that
// were left on the last alarm (or setitimer ITIMER_REAL), else 0.
unsigned int alarm(unsigned int s);

// The user this program acts as (sys.h has it too): root is 0, everyone
// else 1000 and up.
uid_t getuid(void);
// KOS has no user groups (getgid is getuid). Process groups and sessions
// are real: a program starts in its starter's (the shell and desktop give
// each program new ones), and a pty's Ctrl+C signals its foreground group.
uid_t geteuid(void);
gid_t getgid(void);
gid_t getegid(void);
int getgroups(int size, gid_t list[]);
pid_t getpgrp(void);
pid_t getpgid(pid_t pid);
int setpgid(pid_t pid, pid_t pgid);
pid_t getsid(pid_t pid);
pid_t setsid(void);
int setpgrp(void);
int setuid(uid_t uid);     // sys.h's set_uid: only programs root started
int seteuid(uid_t uid);
int setgid(gid_t gid);
int setegid(gid_t gid);
// The name of the user this program acts as.
char* getlogin(void);
int getlogin_r(char* buf, size_t size);
// The system.hostname setting (uname's nodename).
int gethostname(char* name, size_t size);
// KOS has no host id: 0.
long gethostid(void);
// "/dev/console" for the console; NULL with ENOTTY for anything else.
char* ttyname(int fd);
int ttyname_r(int fd, char* buf, size_t size);

// sysconf's names.
#define _SC_ARG_MAX 0
#define _SC_CHILD_MAX 1
#define _SC_CLK_TCK 2
#define _SC_NGROUPS_MAX 3
#define _SC_OPEN_MAX 4
#define _SC_PAGESIZE 30
#define _SC_PAGE_SIZE _SC_PAGESIZE
#define _SC_NPROCESSORS_CONF 83
#define _SC_NPROCESSORS_ONLN 84
#define _SC_PHYS_PAGES 85
#define _SC_AVPHYS_PAGES 86
#define _SC_HOST_NAME_MAX 180
#define _SC_LOGIN_NAME_MAX 71
#define _SC_LINE_MAX 43
#define _SC_IOV_MAX 60
#define _SC_GETPW_R_SIZE_MAX 70
#define _SC_GETGR_R_SIZE_MAX 69
#define _SC_TTY_NAME_MAX 72
#define _SC_SYMLOOP_MAX 173
#define _SC_THREADS 67
#define _SC_MONOTONIC_CLOCK 149
#define _PC_NAME_MAX 3
#define _PC_PATH_MAX 4
#define _PC_PIPE_BUF 5
// A system value: page size 4096, cores KOS has, 100 ticks a second, 64
// open files, its memory in pages... -1 with EINVAL for an unknown name.
long sysconf(int name);
long pathconf(const char* path, int name);
long fpathconf(int fd, int name);
// 4096.
int getpagesize(void);

// pread and pwrite read and write at offset without moving fd's position.
ssize_t pread(int fd, void* buf, size_t n, off_t offset);
ssize_t pwrite(int fd, const void* buf, size_t n, off_t offset);
// A pipe, with O_NONBLOCK (and O_CLOEXEC, ignored) on both ends if asked.
int pipe2(int fds[2], int flags);
// Writes a changed file back to the disk now (as closing it would).
int fsync(int fd);
int fdatasync(int fd);
void sync(void);
// Changes a file's length: the file is a copy in memory until it's closed.
int ftruncate(int fd, off_t length);
int truncate(const char* path, off_t length);
// KOS has no links: readlink fails with EINVAL (nothing is a link), link
// and symlink with ENOSYS.
ssize_t readlink(const char* path, char* buf, size_t size);
int link(const char* from, const char* to);
int symlink(const char* from, const char* to);
// KOS has no file modes past owner and others' read/write: 0 (chown is
// sys.h's fs_chown, for root).
int chown(const char* path, uid_t owner, gid_t group);
int fchown(int fd, uid_t owner, gid_t group);
int lchown(const char* path, uid_t owner, gid_t group);
int nice(int inc);
// Prints prompt and reads a line from the console without showing it
// (a password): the line, without its newline, in a static buffer.
char* getpass(const char* prompt);
// For getopt: the next option letter from argv, or -1 at the end.
extern char* optarg;
extern int optind, opterr, optopt;
int getopt(int argc, char* const argv[], const char* options);

// Copies the calling program: the child shares its memory copy-on-write
// and its descriptors, and only the calling thread carries on in it.
// Returns the child's pid, and 0 in the child. vfork is the same.
pid_t fork(void);
pid_t vfork(void);

// Runs another program in this one's place: same pid, parent, folder and
// descriptors (but FD_CLOEXEC ones are closed), new memory, signal
// handlers back to their defaults. Returns only if it couldn't
// start it: -1 with errno ENOENT, EACCES, ENOEXEC... path may leave out the
// .elf, .elf.b64 or .kbin extension; argv[0] is the name it sees, and envp
// its environment (the rest use environ). The p ones look for a name
// without '/' in PATH's folders; the l ones take argv as arguments ending in
// NULL (execle's envp comes after the NULL).
int execve(const char* path, char* const argv[], char* const envp[]);
int execv(const char* path, char* const argv[]);
int execvp(const char* file, char* const argv[]);
int execvpe(const char* file, char* const argv[], char* const envp[]);
int execl(const char* path, const char* arg0, ...);
int execlp(const char* file, const char* arg0, ...);
int execle(const char* path, const char* arg0, ...);

// What KOS has of POSIX's options (for software that checks).
#define _POSIX_VERSION 200809L
#define _POSIX_THREADS 200809L
#define _POSIX_TIMERS 200809L
#define _POSIX_MONOTONIC_CLOCK 200809L

// Fills buf with n (at most 256) random bytes from the kernel's
// generator (locale.c, with the other odds and ends).
int getentropy(void* buf, size_t n);

__KOS_END_C
#endif //C_UNISTD_H
