# The KOS C library

The C library for KOS programs: standard C and enough of POSIX to port software unchanged (Lua builds against it as it is), plus KOS's own APIs for windows, graphics, the network, sound and cryptography. One library serves both compilers: clang builds it into `build/libc.dylib` (`/.kos/lib/libc.dylib`, which the programs in `userspace/` are dynamically linked with) and `build/libc.a` (for static programs), and `/bin/tcc` builds the same sources for the programs it compiles on KOS.

The headers are the reference: every function is documented where it's declared, including where KOS differs from the standard. This page is the index.

## Using it

| From | How |
|---|---|
| This repo | A `.c` file in `userspace/prog/` (the Programs window), `userspace/cmd/` (`/bin`) or a folder in `games/` is built against it by `make disk`. |
| Anywhere on your computer | `cargo run --release -p kos-cc -- game.c` (see the main README), or link `build/libc.a` (`make libc`) with `-I userspace/libc`. |
| Inside KOS | `tcc -o prog prog.c`, then `run prog` (dynamically linked with `/.kos/lib/libc.dylib`; `-static` links the library in, `-shared` makes a library). |

`userspace/libc` is on the include path, so headers are `#include "stdio.h"` or `#include <stdio.h>`. Every header can be included from C++ too: its declarations have C linkage (`__kos_c.h`). clang's own `<stddef.h>`, `<stdarg.h>`, `<stdbool.h>`, `<float.h>` and `<stdatomic.h>` work alongside it.

A program starts at `int main(int argc, char** argv)` (`crt/crt1.c` calls it, after running a statically linked program's constructors, `.init_array`, and `exit()`s with what it returns), or at a `void _start(void)` of its own, which must call `exit()`. `argv[0]` is the name the program was started by, and the arguments are whatever its starter passed (`/bin/sh` splits and quotes them as any Unix shell does).

## The headers

### Standard C

| Header | What's in it |
|---|---|
| `stdio.h` | `printf` and family (`snprintf`, `asprintf`, `vasprintf`, `dprintf`...), and `FILE` streams: `fopen`, `fread`, `fgets`, `fprintf`, `fseek`..., and the `scanf` family (`sscanf`, `fscanf`...) |
| `stdlib.h` | `malloc`/`calloc`/`realloc`/`free`, `strtol`/`strtod`/`atoi`, `qsort`/`bsearch`, `rand`, `getenv`/`setenv`/`putenv`, `exit`/`atexit`/`abort` |
| `string.h`, `strings.h` | String and memory functions: `memcpy`, `strlen`, `strcmp`, `strstr`, `strtok_r`, `strdup`, `strerror`... |
| `ctype.h` | `isdigit`, `isalpha`, `toupper`..., for ASCII |
| `math.h` | `sin cos tan asin acos atan atan2 sinh cosh tanh asinh acosh atanh exp exp2 expm1 log log2 log10 log1p pow sqrt cbrt hypot erf erfc floor ceil round lround trunc fmod`..., written from scratch (`math.c` explains each) |
| `time.h`, `sys/time.h` | `time`, `localtime`, `gmtime`, `mktime`, `timegm`, `strftime`, `ctime`, `asctime`, `clock`, `gettimeofday` |
| `setjmp.h` | `setjmp`, `longjmp` |
| `signal.h` | `signal`, `sigaction`, `raise`, `kill`, `sigprocmask`, `sigsuspend`, `sigwait`, signal sets |
| `assert.h`, `errno.h`, `limits.h`, `stdint.h`, `inttypes.h`, `locale.h` | The usual definitions; one locale, `"C"` |

### POSIX

| Header | What's in it |
|---|---|
| `unistd.h` | `read`, `write`, `lseek`, `close`, `dup`, `dup2`, `pipe`, `pipe2`, `isatty`, `unlink`, `rmdir`, `access`, `getcwd`, `chdir`, `getpid`, `getppid`, `environ`, `fork`/`vfork`, `execve`/`execv`/`execvp`/`execl`..., `_exit`, `sleep`/`usleep`, `pread`/`pwrite`, `ftruncate`, `fsync`, `sysconf`, `gethostname`, `getopt` (also `getopt.h`)... |
| `spawn.h` | `posix_spawn`, `posix_spawnp`, file actions (`adddup2`, `addopen`, `addclose`) |
| `sys/wait.h` | `waitpid`, `wait`, `wait3`, `WIFEXITED`/`WEXITSTATUS`... |
| `alloca.h` | `alloca` (clang only) |
| `sys/mman.h` | `mmap`, `munmap`, `mprotect`, `madvise` |
| `ucontext.h`, `sys/ucontext.h` | The registers a `SA_SIGINFO` handler gets, to inspect or change before returning |
| `pty.h` | `openpty`, `forkpty`, `login_tty`: pseudo-terminals (the kernel's `pty.rs`) |
| `poll.h`, `sys/select.h` | `poll`, `select`, `pselect` |
| `sys/socket.h`, `netinet/in.h`, `netinet/tcp.h`, `arpa/inet.h`, `netdb.h`, `sys/un.h` | BSD sockets (TCP, UDP), `getaddrinfo`, `gethostbyname`, `inet_pton`... |
| `sys/uio.h` | `readv`, `writev` |
| `termios.h`, `sys/ioctl.h` | `tcgetattr`/`tcsetattr`/`tcflush`, `cfmakeraw`, `tcgetpgrp`/`tcsetpgrp`, `TIOCGWINSZ`, `TIOCSCTTY`, `FIONBIO` |
| `regex.h` | `regcomp`, `regexec`, `regerror`, `regfree`: POSIX basic and extended regular expressions (musl's, in `regex/`) |
| `wctype.h` | `iswalpha`, `towlower`, `wctype`/`iswctype`... (ASCII exactly; above it, a rough guess: no Unicode tables) |
| `term.h`, `curses.h`, `termcap.h` | terminfo and termcap for the console: `setupterm`, `tigetstr`/`tigetnum`/`tigetflag`, `tparm`, `tputs`, `tgetent`, `tgetstr`, `tgoto` (no curses windows) |
| `sys/resource.h`, `sys/times.h` | `getrlimit`, `setrlimit`, `getrusage`, `times` |
| `sys/utsname.h`, `sys/param.h` | `uname`; BSD constants |
| `pwd.h`, `grp.h`, `langinfo.h` | `getpwuid`, `getpwnam`, `getgrgid`...; `nl_langinfo` |
| `dlfcn.h` | `dlopen`, `dlsym`, `dlclose`, `dlerror`, `dladdr`: the dynamic linker's (`userspace/ld`); in a static program `dlopen` fails |
| `link.h`, `elf.h` | `dl_iterate_phdr` over a program's loaded objects; ELF's structures |
| `sched.h` | `sched_yield` |
| `pthread.h` | threads, mutexes, condition variables, read-write locks, spinlocks, barriers, once, keys |
| `semaphore.h` | `sem_init`, `sem_wait`, `sem_post`... |
| `fcntl.h` | `open`, `creat`, `fcntl` |
| `sys/stat.h` | `stat`, `lstat`, `fstat`, `mkdir`, `chmod`, `umask` |
| `dirent.h` | `opendir`, `readdir`, `rewinddir`, `closedir` |
| `sys/types.h` | `ssize_t`, `off_t`, `pid_t`, `uid_t`... |
| `wchar.h` | Wide characters over UTF-8: conversions (`mbrtowc`, `wcrtomb`, `mbsnrtowcs`...), wide strings (`wcslen`, `wcsstr`, `wcstok`, `wmemcpy`...), `wcstol`/`wcstod`, `swprintf`/`wprintf`/`swscanf`, wide I/O (`fgetwc`, `fputws`...), `wcsftime`, `wcwidth`; `stdlib.h` has `mblen`, `mbtowc`, `wctomb`; `printf`'s `%ls` and `%lc` write UTF-8 |
| `net/if.h` | `if_nametoindex`, `if_nameindex`... (one interface, `eth0`), `struct ifreq` |
| `utime.h` | `utime` (fails with `ENOTSUP`: programs can't set a file's times) |
| `memory.h` | The old name for `string.h`'s memory functions |
| `syslog.h` | `openlog`, `syslog`, `setlogmask`... (to stderr: there's no log daemon) |
| `fenv.h`, `endian.h` | Floating-point environment (rounding, exceptions); byte order |
| Linux and BSD extras | `sys/syscall.h` + `linux/futex.h` (`syscall()` by number, futexes), `sys/file.h` (`flock`), `malloc.h`, `ifaddrs.h`, `utmpx.h`, `sys/statvfs.h`, `sys/sysinfo.h`, `sys/prctl.h`, `sys/sendfile.h`, `sys/auxv.h`, `mntent.h`. `sys/epoll.h`, `sys/eventfd.h`, `sys/inotify.h`, `sys/shm.h` and `sys/xattr.h` are there so software builds, but their calls fail with `ENOSYS` |

### KOS

| Header | What's in it |
|---|---|
| `sys.h` | The kernel's side: console I/O, memory, whole-file helpers (`fs_read_all`, `fs_write`...), file descriptors (`fd_*`), arguments, starting and waiting for programs (`spawn`, `spawn_io`, `proc_wait`), users, the clock, sound (`beep`, `play`), random numbers, simple windows, the desktop's clipboard (`clipboard_get`, `clipboard_set`, `clipboard_text`), notifications (`notify`, `notify_urgent`), `uname`, and `last_error()` |
| `net.h` | HTTP and HTTPS requests, `ping`, TCP connections (out and listening) and UDP sockets |
| `crypto.h` | SHA-256/512, HMAC-SHA256, AES-256-GCM, Argon2id passwords, X25519, Ed25519 and base64 |
| `canvas.h` | Windows you draw pixels into, with mouse and keyboard events |
| `render3d.h` | A software 3D renderer for canvases: camera, shapes, terrain, lighting, fog |
| `gl.h` | OpenGL 1.x on the Mac's GPU, with GLSL and HLSL shaders (needs KOS's own QEMU) |
| `syscall.h` | `kos_syscall`, the one way into the kernel, for syscalls nothing else wraps |
| `print/print.h` | Old name for `stdio.h`, kept for older programs |

## Errors

There are two conventions, depending on the layer:

- **Standard and POSIX functions** return `-1` (or `NULL`, or `EOF`) and set `errno` to one of Linux's values, which `strerror()` and `perror()` put into words.
- **KOS's own functions** (`sys.h`, `net.h`, `crypto.h`) return `-1` or `NULL` and leave `errno` alone. `last_error()` returns the kernel's reason as text ("no such file", "permission denied"...), and it stays the same until another call fails.

`gl.h` follows OpenGL: calls set an error for `glGetError()`, and `kgl_error()` has the messages from the `kgl_*` calls and shader compilers.

## How KOS differs

The headers say each of these where it applies. They're collected here so porting is easier to plan.

- **Files are copies in memory.** Opening a file reads all of it; reads, writes and seeks work on the copy, and it's written back when its last descriptor is closed or the program ends. So a write error such as a full disk shows up at `close()` / `fclose()`.
- **Streams aren't buffered.** Every `fwrite`, `fputc` and `fprintf` goes straight to the descriptor, so there's nothing to flush, and `printf` and `fprintf(stdout, ...)` mix freely. `setvbuf` and `fflush` are no-ops.
- **Permissions are simpler.** A file has an owner, who may always read and write it, plus two flags saying whether others may read and write it. There are no groups, execute bits, links or file times. `st_mode` is built from those flags, and the `st_*time` fields are 0. `chmod`, `chown` (root only) and `/bin/chmod`, `/bin/chown` change them.
- **The environment** comes from whoever started the program: its parent's `environ` (or what it gave `posix_spawn`/`execve`), or `PATH=/bin`, `HOME`, `USER` and `LOGNAME` from the shell and desktop. A program with its own `_start` (no crt1) reads it the first time it calls `getenv`.
- **Memory mappings are anonymous.** `mmap` gives each mapping its own region (60 GiB of room) whose pages get memory when first touched, so big reservations are cheap. A file mapping is a private copy read in at `mmap`, and `MAP_SHARED` is the same as `MAP_PRIVATE`: writes never reach the file, and a forked child gets its own copy. Protection is real: `mprotect` changes pages already in use, and breaking it is a `SIGSEGV` a handler can deal with.
- **Signals come from `kill`, `raise`, Ctrl+C, timers and child programs ending** (SIGCHLD). Timers: `alarm`, `setitimer`/`getitimer` (ITIMER_REAL only) and `timer_create` (SIGEV_SIGNAL and SIGEV_NONE; no SIGEV_THREAD). Faults are signals too: SIGSEGV, SIGBUS, SIGILL and SIGTRAP run the faulting thread's handler with a `ucontext_t` it can change, on the `sigaltstack` if it asks. Process groups and sessions work (`setpgid`, `setsid`, `killpg`, `kill(-pgrp)`), and a terminal's Ctrl+C goes to its foreground group. There's no SIGPIPE (a write to a closed pipe gives `EPIPE`), and stopping isn't a thing (SIGSTOP ends the program; there's no job control). A handled signal cuts short `sleep`, `nanosleep`, `poll`, `select`, `pause` and `waitpid` (`EINTR`); other calls finish first. A blocked signal stays pending until it's unblocked (or taken with `sigwait`), even one with no handler, whose default action happens then.
- **Sockets are TCP and UDP over IPv4**, including loopback (`127.0.0.1`). `bind` only picks the port, `connect` waits until it's connected even on a non-blocking socket, and socket options do nothing, except that joining a multicast group fails (`ENOPROTOOPT`). Unix-domain sockets come only from `socketpair` (no named ones: `bind` with a `sockaddr_un` fails), and they can pass descriptors (`SCM_RIGHTS`).
- **Terminals are the console and pseudo-terminals.** Each has its own termios. The console's (`kernel/src/tty.rs`) act on `ICANON` (off: raw reads, with `VMIN` and `VTIME`), `ECHO`, `ISIG` (off: Ctrl+C is a byte) and `ICRNL`/`INLCR`/`IGNCR`; the rest are kept but change nothing, and the shell resets them when a program it ran ends. A pty (`pty.h`, `kernel/src/pty.rs`) has a full line discipline: erase, word-erase and kill, `ISIG`'s ^C and ^\\ to the foreground group, `OPOST`/`ONLCR`, and SIGHUP when the master closes. The Terminal window is a screen terminal (cursor addressing, the alternate screen, colours; `TERM=kos`), and its size comes from `TIOCGWINSZ`, with SIGWINCH when it changes. `getpass` reads a line without echo, and `/bin/keys` (`userspace/cmd/keys.c`) shows raw mode at work: the bytes each key sends.
- **Threads** are kernel tasks sharing the program's memory and files, spread over the program cores (two under QEMU). Each has its own `errno`, signal mask and thread-local storage (clang's `__thread`; tcc has none). `exit()` or a crash in any thread ends them all. `pthread_cancel` only sets a flag for `pthread_testcancel`, and mutexes, condition variables and semaphores can't be shared between programs.
- **Processes work as on Unix.** `fork` copies the program copy-on-write (only the calling thread carries on in the child), and `execve` and friends replace it in place, keeping its pid and descriptors (except `FD_CLOEXEC` ones). `system()` and `popen()` run `/bin/sh -c` (dash). `posix_spawn` starts a program beside this one without copying it, but the new program gets only descriptors 0-2 (file actions onto those work). Program paths may leave out `.elf`, `.elf.b64` or `.kbin`. `waitpid` statuses always say the program exited (Ctrl+C gives 130, killed 137, crashed 139).
- **The console only gives input to programs started with `run`.** For any other program, reading stdin from the console gets end-of-file at once. Ctrl+D on an empty line is end-of-file.
- **Numbers:** `strtol` and friends don't detect overflow (no `ERANGE`). `strtod` has no hex floats. `printf` has no `%n` or `L`. The maths functions don't set `errno`.
- **Only `"C"`, in UTF-8:** there are no other locales. Wide characters are Unicode code points, converted to and from UTF-8.
- **`stdlib.h` includes `sys.h`**, KOS's own functions (`alloc`, `spawn`...), for KOS programs. Software ported from elsewhere, which may use those names itself, defines `KOS_STANDARD_HEADERS` to leave it out.
- **Not here yet:** CPU-time timers (ITIMER_VIRTUAL, ITIMER_PROF), SIGEV_THREAD timers, IPv6, links, file times (`utime` fails with `ENOTSUP`), shared memory (`MAP_SHARED`, `shm*`), `epoll`, `eventfd`, `inotify`, stopping programs (job control), and named Unix sockets.

## The sources

| File | What |
|---|---|
| `sys.c` | `sys.h`: the syscall wrappers, `exit`/`atexit`, arguments |
| `syscall.s` | `kos_syscall`: the `svc` instruction (tcc can't do inline asm) |
| `stdio.c` | The `printf` formatter and its front ends |
| `scanf.c` | The `scanf` family |
| `wchar.c` | `wchar.h`'s conversions, and `stdlib.h`'s multibyte functions |
| `wide.c` | the rest of `wchar.h`, and `wctype.h`'s `_l` functions |
| `int128.c` | 128-bit division (`__udivti3` and the rest), which clang calls for `__int128` (not built by tcc) |
| `file.c` | File descriptors, `FILE` streams, `sys/stat.h`, `dirent.h`, `assert` |
| `stdlib.c` | `malloc` and friends, number parsing, `qsort`, `rand`, the environment, `locale.h` and `signal.h` |
| `string.c` | `string.h` |
| `math.c`, `fp.s` | `math.h`. `fp.s` has `sqrt`, `sqrtf` and rounding as single instructions |
| `process.c` | `fork`, `spawn.h`, the exec family, `system`/`popen`, `getppid`, `sys/wait.h` |
| `posix.c` | `sys/mman.h`, POSIX clocks and sleeping, `signal.h`, `poll`/`select`, `readv`/`writev`, `termios.h`, `sys/resource.h`, `pwd.h`, `dlfcn.h`, `getopt` and the rest of `unistd.h` |
| `socket.c` | `sys/socket.h`, `arpa/inet.h`, `netdb.h` |
| `regex/` | `regex.h`: musl 1.2.5's TRE matcher, almost unchanged (see `regex/README.md`) |
| `wctype.c` | `wctype.h` |
| `at.c` | The `*at` functions (`openat`, `fstatat`, `utimensat`...) |
| `linux.c` | Linux's own interfaces ported software uses: `syscall()`, futexes, `flock`, `getifaddrs`, login records, and the `ENOSYS` stubs |
| `locale.c` | POSIX 2008's locale objects and the `_l` functions (all the one `"C"` locale), and odds and ends: `strxfrm`, `strerror_r`, `getentropy`... |
| `fenv.c`, `mathx.c` | `fenv.h`; the rest of `math.h` (the C99 extras) |
| `terminfo.c` | `term.h`: one built-in terminal, "kos" (VT100/xterm-like), as there's no terminfo database |
| `pthread.c` | `pthread.h`, `semaphore.h`, `errno` per thread, the library's own lock |
| `atomic.s` | Atomic compare-and-swap, swap and add, and the thread pointer (as encodings: tcc's assembler can't write them) |
| `time.c` | `time.h` and `gettimeofday` |
| `setjmp.s` | `setjmp`, `longjmp` |
| `net.c`, `crypto.c` | `net.h`, `crypto.h` (Curve25519 and base64 are done here; the rest by the kernel) |
| `canvas.c`, `font8x8.c` | `canvas.h` and its 8x8 font |
| `render3d.c` | `render3d.h` |
| `gl.c` | `gl.h`: OpenGL's state, kept in the program, sent to the kos-gl device as a command buffer |
| `crt/` | `crt1.c` (`_start` → `main`); `crti.c` and `crtn.c` are empty start files for tcc |
