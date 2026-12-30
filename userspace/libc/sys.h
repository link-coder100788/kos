#ifndef C_SYS_H
#define C_SYS_H

#include "__kos_c.h"
__KOS_BEGIN_C

// The KOS C library. clang builds it into the programs in userspace/ and
// build/libc.a; tcc builds it for the programs it compiles, on KOS and in
// `make tcc-progs`. So its syscalls all go through kos_syscall (syscall.h,
// syscall.s): tcc can't compile inline asm that does `svc`.
//
// A program starts at `int main(int argc, char** argv)` (crt1.c's _start
// calls it, then exit() with what it returns; argv[0] is "program", since
// KOS doesn't pass a program its name), or at a `void _start(void)` of its
// own, which must end with exit(status) (returning from it is exit(0)).
//
// This header is the kernel's side of things. The rest of the library is
// ordinary C on top of it: string.h, ctype.h, stdlib.h (malloc, strtol,
// qsort, rand...), stdio.h (printf, FILE streams), unistd.h / fcntl.h /
// sys/stat.h / dirent.h (POSIX's files), math.h, time.h, net.h (HTTP,
// TCP and UDP), crypto.h (hashes and encryption), canvas.h (pixel
// windows), render3d.h (software 3D) and gl.h (OpenGL). README.md in this
// folder is the index.
//
// Calls that can fail return -1 (or NULL) and keep the reason, which
// last_error() returns.
//
// Syscalls: `svc #n`, arguments in x0-x4, a sub-command in x16 for 4-7,
// 12-13 and 15-18, the result in x0 (-1 for failure). The README's "Syscalls"
// table has every sub-command and its arguments.
//
//   svc  what           libc
//    0   exit           exit
//    1   write a byte   write_byte (to stdout)
//    2   write bytes    write_bytes, write_str, printf (to stdout)
//    3   read a line    readln (from stdin)
//    4   memory         alloc*, free, mem_free, mem_total, mem_size
//    5   files          fs_write, fs_read, fs_list, fs_remove, fs_mkdir, fs_cwd,
//                       fs_attrs, fs_chmod, fs_chown, fs_chdir, fs_stat,
//                       fs_rename
//    6   windows        ui_*, canvas_*, clipboard_*
//    7   time           sleep_ms, sleep_s, uptime_ms, unix_time, utc_offset
//    8   dump           dump
//    9   yield          yield
//   10   arguments      args
//   11   random         random_bytes
//   12   network        http_*, ping, net_address, tcp_*, udp_* (net.h)
//   13   processes      spawn, proc_*, last_error, getuid,
//                       user_name, user_id, user_login, set_uid
//   14   system info    uname
//   15   crypto         sha256, sha512, hmac_sha256, aes_gcm_* (crypto.h)
//   16   sound          snd, beep, play, play_file, snd_stop, snd_busy
//   17   descriptors    fd_open, fd_read, fd_write, fd_close, fd_seek, fd_dup,
//                       fd_dup2, fd_pipe, fd_isatty, fd_stat
//   18   GPU            kgl_* and gl* (gl.h)
//
// Each program runs in user mode in its own address space: it sees only
// its own code, data, heap and stack (up to 8 MiB, growing as it's used), so a
// bug can't hurt the kernel
// or other programs; it just gets the program killed.

__KOS_END_C
#include <stdint.h>
__KOS_BEGIN_C
__KOS_END_C
#include <stddef.h>
__KOS_BEGIN_C

// ---- process -------------------------------------------------------------

// Ends the program with an exit status: 0 for success, anything else
// (up to 255) for failure, as a shell's && and || see it. Its open files
// are closed (and written back) first. Returning from _start is exit(0).
__attribute__((noreturn)) void exit(int status) __KOS_NOTHROW;

// Gives the rest of this time slice to other tasks.
void yield(void) __KOS_NOTHROW;

// Sleeps for at least `ms` milliseconds (rounded up to 10 ms).
void sleep_ms(uint64_t ms) __KOS_NOTHROW;

// Sleeps for at least `s` seconds.
void sleep_s(uint64_t s) __KOS_NOTHROW;

// Prints the CPU registers to the console.
void dump(void) __KOS_NOTHROW;

// Copies up to max_len bytes of the program's command-line arguments
// (everything typed after its name, e.g. "-n main notes.txt") into buf,
// without a terminating NUL. Returns their full length (so args(NULL, 0)
// measures them).
long args(char* buf, size_t max_len) __KOS_NOTHROW;

// Reads the arguments and splits them at spaces (there's no quoting):
// fills argv with up to max words, pointing into a buffer it allocates
// and never frees, and returns how many. Unlike main's argv, there's no
// program name first and no NULL after the last.
int get_argv(char** argv, int max) __KOS_NOTHROW;

// Why the last call that returned -1 or NULL failed (files, network,
// processes, random numbers), as a NUL-terminated string. It stays the
// same until another call fails.
const char* last_error(void) __KOS_NOTHROW;

// ---- other programs --------------------------------------------------------
// Programs are identified by their task id, as `ps` and the Task Manager
// show it. A program started by another never gets keyboard input from
// the console, but can be given a pipe or file to read (spawn_io).

// Starts the program at `path` (an .elf, .elf.b64 or .kbin) with `args` as
// its arguments (may be NULL). It gets this program's stdin, stdout and
// stderr. Returns its id, or -1.
long spawn(const char* path, const char* args) __KOS_NOTHROW;

// spawn, but the program's stdin, stdout and stderr are this program's
// descriptors fds[0], fds[1] and fds[2] (-1 for the same as ours): e.g.
// { -1, pipe_fds[1], -1 } to read what it prints from pipe_fds[0]. Close
// our copy of the write end afterwards, or reading never ends.
long spawn_io(const char* path, const char* args, const int fds[3]) __KOS_NOTHROW;

// Waits until program `id` has ended, and returns its exit status: what it
// passed to exit(), or 130 if Ctrl+C ended it, 137 if it was killed, 139
// if it crashed. -1 if there's no such program. Once this returns, what it
// wrote to files is on the disk.
long proc_wait(long id) __KOS_NOTHROW;

// spawn, then proc_wait: the exit status, or -1 if it couldn't start.
long run_program(const char* path, const char* args) __KOS_NOTHROW;

// Ends program `id`. Returns 0, or -1.
long proc_kill(long id) __KOS_NOTHROW;

// Whether program `id` is still running (1 or 0).
int proc_running(long id) __KOS_NOTHROW;

// This program's own id.
long proc_self(void) __KOS_NOTHROW;

// Every task (kernel and program) as text: a line each of "id core state
// cpu% kind name", tab-separated, then "core N idle%" lines. Copies up to
// max bytes into buf and returns the full length (`ps` prints it).
long proc_tasks(char* buf, size_t max) __KOS_NOTHROW;

// ---- users -------------------------------------------------------------------
// A program acts as the user who started it (root is uid 0, everyone else
// 1000 and up): it can only read and write what they can.

// The uid this program acts as (unistd.h's uid_t is the same type).
unsigned int getuid(void) __KOS_NOTHROW;

// Copies uid's account name into buf, NUL-terminated (the number, if no
// account has it). Returns its length, or -1 if it doesn't fit.
long user_name(long uid, char* buf, size_t max) __KOS_NOTHROW;

// The uid of the account called name, or -1.
long user_id(const char* name) __KOS_NOTHROW;

// Checks name's password (slowly, on purpose: a second more when it's
// wrong). Returns their uid if it's right, else -1.
long user_login(const char* name, const char* password, size_t len) __KOS_NOTHROW;

// Acts as uid from now on: what it can read and write, and who the
// programs it starts belong to. Only programs root started may (sshd does,
// for whoever logs in, and goes back to root after). Returns 0 or -1.
long set_uid(long uid) __KOS_NOTHROW;

// ---- time ------------------------------------------------------------------
// See time.h for dates.

// Milliseconds since KOS started: for timing and animation.
uint64_t uptime_ms(void) __KOS_NOTHROW;

// Seconds since 1970-01-01 00:00 UTC, or -1 if there's no clock.
long unix_time(void) __KOS_NOTHROW;

// How many seconds the local time zone is ahead of UTC.
long utc_offset(void) __KOS_NOTHROW;

// ---- sound -------------------------------------------------------------------
// One voice, like a PC speaker: each call replaces whatever was playing,
// and a program's sound stops when it ends. These return 0, or -1 if
// there's no sound device (or bad notes; last_error() says what).

// Plays a steady square-wave tone of `hz` until something else plays;
// snd(0) is silence.
long snd(uint32_t hz) __KOS_NOTHROW;

// A short beep; returns once it's over.
long beep(void) __KOS_NOTHROW;

// Plays a tune and returns once it's over (or something else replaced it),
// e.g. play("T140 O4 C D E8 F#8 G2"):
// notes C-B (# sharp, - flat) with a length (4 = quarter, 8 = eighth, a `.`
// for dotted), R for a rest, On/</> for the octave, Tn tempo, Ln default
// length. The README's Sound section has the details.
long play(const char* notes) __KOS_NOTHROW;

// Plays a WAV file (uncompressed PCM, up to 3 minutes) and returns once
// it's over (or something else replaced it).
long play_file(const char* path) __KOS_NOTHROW;

// Stops whatever is playing.
long snd_stop(void) __KOS_NOTHROW;

// 1 while something is playing (e.g. a song from play()), else 0.
int snd_busy(void) __KOS_NOTHROW;

// ---- random numbers ------------------------------------------------------------

// Fills buf with len random bytes from the kernel's generator (ChaCha20,
// seeded by the CPU's hardware one). Returns 0, or -1 if the CPU has no
// hardware generator. (stdlib.h's rand() is quicker for
// games; this is for keys and seeds.)
long random_bytes(void* buf, size_t len) __KOS_NOTHROW;

// 64 random bits (0 if there's no generator).
uint64_t random_u64(void) __KOS_NOTHROW;

// ---- console ---------------------------------------------------------------
// These write to stdout, which is the serial console and the Terminal
// unless whoever started the program gave it a pipe or a file (ksh does
// for `|` and `>`). For programs started with `bg` it's thrown away.

// Writes the one byte *byte.
void write_byte(const uint8_t* byte) __KOS_NOTHROW;

// Writes len bytes.
void write_bytes(const uint8_t* bytes, size_t len) __KOS_NOTHROW;

// Writes a NUL-terminated string.
void write_str(const char* str) __KOS_NOTHROW;

// Writes a NUL-terminated string and a newline.
void writeln(const char* str) __KOS_NOTHROW;

// Reads the next line from stdin and copies up to max_len bytes of it
// into buf, without the newline and without a terminating NUL. Returns the
// number of bytes copied, or -1 at the end of the input. On the console
// (the usual stdin) that waits for a line to be typed, and only programs
// started with `run` get input; for any other, this returns 0 straight
// away. A pipe or file gives -1 once it has no more lines.
long readln(char* buf, size_t max_len) __KOS_NOTHROW;

// ---- memory ----------------------------------------------------------------
// The heap is the program's own memory, after its image. It grows as needed,
// as far as free RAM allows, and freeing gives whole pages back to the
// system. Memory is 16-byte aligned. Whatever a program hasn't freed goes
// away with it when it exits.

// size bytes, not zeroed (stdlib.h's malloc), or NULL if memory ran out.
void* alloc(size_t size) __KOS_NOTHROW;

// n things of size bytes each (size * n bytes), not zeroed, or NULL.
void* alloc_n(size_t size, int n) __KOS_NOTHROW;

// Like alloc / alloc_n, but zeroed (alloc_z is calloc).
void* alloc_z(size_t size) __KOS_NOTHROW;
void* alloc_n_z(size_t size, int n) __KOS_NOTHROW;

// Gives back memory from any of the alloc functions. free(NULL) does nothing.
void free(void* ptr) __KOS_NOTHROW;

// Free and total bytes of this program's heap, counting the free RAM it
// could still grow into.
size_t mem_free(void) __KOS_NOTHROW;
size_t mem_total(void) __KOS_NOTHROW;

// How many bytes the allocation at ptr has room for (at least what was
// asked for), or 0 if ptr isn't one.
size_t mem_size(void* ptr) __KOS_NOTHROW;

// ---- files -------------------------------------------------------------------
// Paths are relative to this program's current folder (fs_cwd); "/"
// starts at the top of the disk. Names are case-sensitive, and folders
// are separated by "/". Whoever runs the program must be allowed to read
// (or write) what it touches: see fs_attrs. last_error() says why a call
// failed ("no such file", "permission denied", "disk is full"...).

// Creates or replaces a file. Returns 0, or -1 on error.
long fs_write(const char* path, const void* data, size_t len) __KOS_NOTHROW;

// Reads up to max_len bytes of a file into buf. Returns the file's full
// size (which may be more than max_len), or -1 on error.
long fs_read(const char* path, void* buf, size_t max_len) __KOS_NOTHROW;

// A file's size, or -1 if it isn't there (or is a folder).
long fs_size(const char* path) __KOS_NOTHROW;

// Reads a whole file into memory, with a NUL after it. Returns it (free()
// it when done) and its size in *len (len may be NULL), or NULL.
char* fs_read_all(const char* path, size_t* len) __KOS_NOTHROW;

// Adds data to the end of a file, creating it if need be. Returns 0 or -1.
long fs_append(const char* path, const void* data, size_t len) __KOS_NOTHROW;

// Deletes a file or an empty folder. Returns 0 or -1.
long fs_remove(const char* path) __KOS_NOTHROW;

// Makes a folder. Returns 0 or -1.
long fs_mkdir(const char* path) __KOS_NOTHROW;

// Copies this program's current folder into buf, NUL-terminated. Returns
// its length, or -1 if it doesn't fit. A program starts in the folder of
// whoever started it (the shell's, or the program that spawned it), and
// relative paths start there.
long fs_cwd(char* buf, size_t max_len) __KOS_NOTHROW;

// Makes path this program's current folder (and the one programs it
// starts begin in). Returns 0 or -1.
long fs_chdir(const char* path) __KOS_NOTHROW;

// Who may use a file or folder: its owner always may; others may read it
// (a folder: look inside) if `read`, and write it (a folder: add and
// remove things in it) if `write`. Root may do anything.
typedef struct {
    long owner;   // a uid; user_name() gives the name
    int read;
    int write;
} fs_attrs_t;

// Fills *attrs for path. Returns 0 or -1.
long fs_attrs(const char* path, fs_attrs_t* attrs) __KOS_NOTHROW;

// Sets whether others may read and write path: 1 may, 0 may not, -1 leaves
// it as it is. Only its owner (or root) may. Returns 0 or -1.
long fs_chmod(const char* path, int read, int write) __KOS_NOTHROW;

// Gives path to uid. Only root may. Returns 0 or -1.
long fs_chown(const char* path, long uid) __KOS_NOTHROW;

typedef struct {
    char name[256];
    int is_dir;
    uint32_t size;   // 0 for folders
} fs_entry_t;

// Lists a folder (not "." or ".."). Returns an array of *count entries
// (free() it when done), or NULL on error.
fs_entry_t* fs_list(const char* path, int* count) __KOS_NOTHROW;

// What a file, folder or file descriptor is (fs_stat, fd_stat).
enum { KOS_FILE = 1, KOS_FOLDER, KOS_CONSOLE, KOS_NULL, KOS_PIPE, KOS_SOCKET };
typedef struct {
    uint64_t size;   // a file's size; 0 for the rest
    uint32_t kind;   // one of the KOS_* kinds above
    uint32_t owner;  // a uid: for a descriptor, whoever opened it
    uint32_t flags;  // 1: others may read; 2: others may write (0 from fd_stat)
    uint32_t pad;
} kos_stat_t;

// Fills *st for path. Returns 0 or -1.
long fs_stat(const char* path, kos_stat_t* st) __KOS_NOTHROW;

// Moves or renames `from` to `to`, replacing a file (or empty folder, for a
// folder) already there. Returns 0 or -1.
long fs_rename(const char* from, const char* to) __KOS_NOTHROW;

// ---- file descriptors ----------------------------------------------------------
// Numbered handles on files, pipes and the console, like Unix's. 0, 1 and
// 2 are stdin, stdout and stderr; a program gets them from whoever started
// it. KOS reads and writes whole files, so an open file is a copy in
// memory: it's written back to the disk when its last descriptor is
// closed, or when the program ends. Calls return -1 on error
// (last_error() says why).

#define STDIN_FD 0
#define STDOUT_FD 1
#define STDERR_FD 2

// fd_open flags (Linux's values; combine one of the first three with |).
#define FD_READ 0         // O_RDONLY
#define FD_WRITE 1        // O_WRONLY
#define FD_READ_WRITE 2   // O_RDWR
#define FD_CREATE 0100    // O_CREAT: make it if it isn't there
#define FD_EXCLUSIVE 0200 // O_EXCL: with FD_CREATE, fail if it is
#define FD_TRUNCATE 01000 // O_TRUNC: empty it first
#define FD_APPEND 02000   // O_APPEND: every write goes at the end

// Opens `path` (relative to the current folder) as the lowest free
// descriptor, reading the whole file into memory. Returns it, or -1.
long fd_open(const char* path, int flags) __KOS_NOTHROW;

// Reads up to max bytes. Returns how many (0 at the end of the input). A
// pipe waits for something to read; the console waits for a line.
long fd_read(long fd, void* buf, size_t max) __KOS_NOTHROW;

// fd_read, but returns -2 at once if a pipe has nothing to read yet.
long fd_read_now(long fd, void* buf, size_t max) __KOS_NOTHROW;

// Writes len bytes; returns how many. A full pipe waits for room.
long fd_write(long fd, const void* data, size_t len) __KOS_NOTHROW;

// fd_write, but writes only what fits in a pipe now: -2 if nothing does.
long fd_write_now(long fd, const void* data, size_t len) __KOS_NOTHROW;

// Closes a descriptor. Returns 0, or -1 if writing the file back failed.
long fd_close(long fd) __KOS_NOTHROW;

// Moves a file's position (whence: 0 from the start, 1 from here, 2 from
// the end). Returns the new position.
long fd_seek(long fd, long offset, int whence) __KOS_NOTHROW;

// Another descriptor for the same thing (and the same position).
long fd_dup(long fd) __KOS_NOTHROW;

// Makes descriptor `to` the same as `fd`, closing what `to` was. Returns to.
long fd_dup2(long fd, long to) __KOS_NOTHROW;

// A pipe: fds[1] writes, fds[0] reads it. Returns 0.
long fd_pipe(int fds[2]) __KOS_NOTHROW;

// 1 if fd is a terminal (the console or a pty), else 0.
int fd_isatty(long fd) __KOS_NOTHROW;

// Fills *st for an open descriptor; a file's size is what it is now,
// with this program's unsaved writes. Returns 0 or -1.
long fd_stat(long fd, kos_stat_t* st) __KOS_NOTHROW;

// Reads everything from fd until the end of its input (e.g. stdin, when
// it's a pipe), with a NUL after it. Returns it (free() it when done) and
// its size in *len (len may be NULL), or NULL.
char* fd_read_all(long fd, size_t* len) __KOS_NOTHROW;

// ---- windows -----------------------------------------------------------------

// Simple windows made of labels and buttons, laid out by hand. For
// anything you draw yourself (graphics, games, editors), see canvas.h.

// One element of a window. Build them with ui_label / ui_button.
// (For labels, h is 0 and w packs the color and scale.)
typedef struct {
    size_t x, y, w, h;
    const char* text;
} ui_element_t;

// Text at (x, y) in the given color; scale 1 is 8 pixels tall.
static inline ui_element_t ui_label(size_t x, size_t y, const char* text, uint8_t r, uint8_t g, uint8_t b, uint8_t scale) {
    ui_element_t e = { x, y, (size_t)r | ((size_t)g << 8) | ((size_t)b << 16) | ((size_t)scale << 24), 0, text };
    return e;
}

// A w x h button at (x, y) with text in the middle. ui_poll_event says
// when it's clicked.
static inline ui_element_t ui_button(size_t x, size_t y, size_t w, size_t h, const char* text) {
    ui_element_t e = { x, y, w, h, text };
    return e;
}

// Opens a window on the desktop with `count` elements. Coordinates are
// relative to its content area; the window is sized to fit. The texts are
// copied, so they needn't outlive the call. Returns the window's id, or
// -1. A program's windows close when it ends.
long ui_create_window(const char* title, const ui_element_t* elements, size_t count) __KOS_NOTHROW;

// Closes one of this program's windows.
void ui_close_window(long id) __KOS_NOTHROW;

// Returns 0 if nothing happened, n + 1 if element n (a button) was
// clicked, or -1 if the user closed the window.
long ui_poll_event(long id) __KOS_NOTHROW;

// Opens the kernel's built-in test window. Returns its id.
long ui_test_window(void) __KOS_NOTHROW;

// The desktop's clipboard, shared by every window: what's copied in the
// Terminal, the Browser, a text box or another program can be pasted here,
// and the other way round. Text is UTF-8, up to 1 MiB.
//
// Puts len bytes of text on the clipboard. 0, or -1 (last_error says why).
long clipboard_set(const char* text, size_t len) __KOS_NOTHROW;
// Copies up to max bytes of the clipboard into buf (not NUL-terminated),
// and returns its whole length: pass max 0 to ask how big it is.
long clipboard_get(char* buf, size_t max) __KOS_NOTHROW;
// The clipboard as a NUL-terminated string from malloc (free it), or NULL.
char* clipboard_text(void) __KOS_NOTHROW;

// Notifications: a title and a body (either may be several words; the body
// may be "") that pop up in the desktop's corner for a few seconds and stay
// in the list behind the taskbar's bell, marked as from this program.
// notify_urgent's stays up until clicked. Returns its id, or -1
// (last_error says why: no title, or too many waiting).
long notify(const char* title, const char* body) __KOS_NOTHROW;
long notify_urgent(const char* title, const char* body) __KOS_NOTHROW;

// ---- the system ------------------------------------------------------------------

#define UTS_LEN 65

// Each field NUL-terminated: sysname "KOS", nodename the system.hostname
// setting, release "0.1.0", version "KOS Kernel 0.1.0" and machine
// "aarch64". (`uname -a` prints them.)
// (sys/utsname.h's struct utsname is the same thing.)
#ifndef C_UTSNAME_DEFINED
#define C_UTSNAME_DEFINED
struct utsname {
    char sysname[UTS_LEN];
    char nodename[UTS_LEN];
    char release[UTS_LEN];
    char version[UTS_LEN];
    char machine[UTS_LEN];
};
#endif
typedef struct utsname utsname_t;

// Fills *buf with the system's name, node, release, version and machine.
// Returns 0, or -1 for a bad buffer.
int uname(struct utsname* buf) __KOS_NOTHROW;

__KOS_END_C
#endif //C_SYS_H
