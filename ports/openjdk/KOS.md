# OpenJDK on KOS

OpenJDK 27.0.1.1 (the `jdk-27.0.1.1-ga` tag of
<https://github.com/openjdk/jdk27u>, from
<https://github.com/openjdk/jdk27u/archive/refs/tags/jdk-27.0.1.1-ga.tar.gz>,
sha256 `024dd1810fd02991a02e9ca1f5f74f69b3e9c5f1d35e926bddea033704397bb0`).
OpenJDK is GPL-2.0 with the Classpath Exception. The source isn't kept in
this repository (it's 120 MB packed, 800 MB unpacked): the build
downloads it into `build/openjdk/`.

## What is built where

Everything is compiled on the Mac.

- **HotSpot (`libjvm.so`).** Cross-compiled with clang against KOS's C
  library and libc++. It's the **server VM**, the one Linux on AArch64
  gets: the template interpreter (machine code generated at startup) and
  both JITs, C1 and C2, which compile hot Java methods to AArch64 code at
  run time. The garbage collectors are Parallel (the default here) and
  Serial; G1, ZGC and Shenandoah, and JFR, are left out for now.
  `JDK_VM=zero make openjdk` builds **Zero** instead, HotSpot's portable
  interpreter in C++ (no JIT, 10–20× slower), which is how the port
  started.
- **java.base's native libraries** (`libjava`, `libnio`, `libnet`,
  `libzip`, `libjimage`, `libjli`, ...) and the `java` and `javac`
  launchers. These are cross-compiled the same way.
- **The Java classes.** These are the same on every machine. They're
  compiled by the Mac's JDK of the **same release** (Homebrew's `openjdk`,
  27.0.1.1), which OpenJDK's build uses as both its boot JDK and its
  "build JDK", so no Java runs on KOS during the build.
- **The image, `/jdk`.** The Mac's `jlink` links the modules (with KOS's
  native libraries) into a runtime image: `java.base`, and `javac`'s:
  `jdk.compiler`, `java.compiler`, `jdk.internal.opt` and `jdk.zipfs`,
  which are all Java. `ct.sym` comes too, so `javac --release <n>` works.
  There's no desktop (AWT, Swing) and no `jshell`. The `MODULES` line in
  `build.sh` lists them.

OpenJDK's build thinks it's cross-compiling for `aarch64-unknown-linux-musl`.
KOS's C library has enough of Linux's (and musl's) interface for that: the
`linux` sources are used throughout. A few things fail at run time
instead (see below).

## Files here

| File | What it is |
|---|---|
| `build.sh` | What `make openjdk` runs. It downloads and checks the source, patches it, configures it, builds HotSpot and the modules (`make java.base jdk.compiler ...`), then makes a `.jmod` of each with the Mac's `jmod` and links them with its `jlink` into `build/openjdk/disk/jdk`. It compiles `JavaDemo` into `/jdk/demo` and builds `/bin/java` and `/bin/javac`. Each step is skipped if it's done. |
| `configure-kos.sh` | Runs OpenJDK's `configure`: the server VM (or Zero), release build, headless, bundled zlib, no CDS archive, libc++ linked dynamically, KOS's libffi, `kos-cc` as the compiler, `host-cc` for the tools the build runs on the Mac, and `rust-ar`/`rust-nm`/`rust-objcopy` as the binutils. Each VM is built in its own folder, `build/openjdk/out-server` or `out-zero`. |
| `host-cc`, `host-c++` | The compiler for the tools OpenJDK's build makes and runs on the Mac (C2's `adlc`): Apple's clang, without the GNU linker flags (`$ORIGIN` rpaths, `--disable-new-dtags`) that OpenJDK gives every executable when the target is Linux. |
| `kos-cc`, `kos-c++` | The compiler: clang for `aarch64-none-elf` with KOS's headers (and libc++'s for C++), linking a dynamically linked PIE (`/.kos/lib/ld.so`) or a `.so` against `libc.dylib`, `libffi.dylib` and, for C++, libc++. It drops the flags meant for glibc (`-lpthread`, `-ldl`, `-Wl,-z,defs`, ...). It defines `__KOS__`, and `__linux__` for C only: java.base's generated constants check for it, while HotSpot's C++ is told it's Linux by its build. |
| `patches/` | The changes to OpenJDK, all marked "KOS patch". `libraries-m4.patch` stops configure looking for the desktop's libraries (ALSA, CUPS, fontconfig, FreeType, X11). `DefaultSelectorProvider-java.patch` makes NIO's selectors use `poll`, because KOS has no epoll. |
| `java.c` | `/bin/java` and `/bin/javac` (built with `-DTOOL="javac"`): runs `/jdk/bin/java` (or `javac`) with the same arguments. The JDK's launcher finds the JDK from the path it was loaded from (`/proc/self/exe`), so it has to run from `/jdk/bin`. |
| `JavaDemo.java` | The test program (`/jdk/demo/JavaDemo.class`). It covers records and streams, the JVM's own exceptions (null pointers, array bounds, a stack overflow), threads, files, sockets on loopback (127.0.0.1) through a Selector, a loop hot enough for C2, `BigInteger` and Unicode. It prints `java ok`. The kernel's `test_java_runs` runs it interpreted (`-Xint`), with C1 alone, and with both JITs, and checks that C2 compiled the loop; and `test_javac_runs` compiles a program with `javac` on KOS and runs that. |

## Building and running it

    make openjdk    # about an hour the first time, at low priority
                    # (JDK_JOBS=6 jobs); logs in build/openjdk/*.log
    make disk       # 96 MiB bigger, with /jdk and /bin/java on it

It needs, on the Mac:

- JDK 27.0.1.1 (`brew install openjdk`, or set `JDK_HOME`);
- GNU make 4 (`brew install make`);
- cargo-binutils.

In KOS:

    java -version                          # "Server VM ... mixed mode"
    java -cp /jdk/demo JavaDemo
    java -XX:+PrintCompilation -cp . Main  # what the JITs compile, and when
    javac -d classes Main.java && java -cp classes Main
    java Main.java          # compiles in memory and runs it
    java -jar app.jar

`/jdk` is the `openjdk` package (`pkg install openjdk` when a repository
has it: CI doesn't build it). `make clean-openjdk` removes the build, but
keeps the download and the unpacked source.

## The JIT, and what it needed from KOS

On a small CPU benchmark (a sieve and a `HashMap`, under QEMU with
hardware virtualization), the template interpreter takes 2.3 s, C1 alone
0.12 s and C1 with C2 0.15 s; the Mac's own JVM, 0.08 s. Zero is slower
than the template interpreter.

What the server VM needs from the kernel, and where KOS does it:

- **Faults as signals, with registers it can change.** Compiled code
  doesn't test for null: it loads, and HotSpot's SIGSEGV handler turns
  the fault into a `NullPointerException` by moving the program counter
  to a stub. Safepoints are a load from a page HotSpot protects, and stack
  overflows hit guard pages it protects in each thread's stack. KOS's
  fault signals (`siginfo_t`, Linux's `ucontext_t`), real `mprotect` and
  `sigaltstack` are those.
- **Code it writes and runs.** The code cache is mapped readable,
  writable and executable at once, as on Linux (KOS doesn't set
  SCTLR.WXN), and HotSpot cleans the caches itself (KOS lets programs do
  that: SCTLR.UCI).
- **`mmap` address hints.** On AArch64, HotSpot puts its compressed class
  space at an address its code can decode with one instruction
  (`0x38_0000_0000`, say), and asks for one with a hint. KOS used to
  ignore hints; it now honors them as Linux does, when nothing is there.
- **What the CPU can do.** HotSpot generates LSE atomics, CRC32, AES and
  SHA instructions when `getauxval(AT_HWCAP)` says the CPU has them. KOS's
  kernel works the bits out from the CPU's ID registers (`arch/hwcap.rs`),
  as Linux does. SVE is never reported: KOS doesn't turn it on for
  programs or save its registers.

BEAM's JIT (BeamAsm) needs the same things, so Erlang could get one too.

## Why `jlink` sees the Mac's build string

`jlink` only links a `java.base` from its own build: it compares the
build string in `java.base`'s `release.txt` with its own. The classes are
compiled from the same release, but the strings differ, so `build.sh`
copies the Mac JDK's `release.txt` into the module before `jmod`. `java
-version` still says `27.0.1.1-internal`, KOS's build.

## Constants from KOS's headers

Some of java.base's Java code holds numbers from C headers: `AT_FDCWD`,
`O_*` flags, socket options and so on. They are generated from KOS's
headers into `out/support/gensrc/java.base` when java.base is first
built. OpenJDK's build doesn't regenerate them when a header changes, so
`build.sh` deletes them, and java.base's compiled classes, whenever a
header in `userspace/libc` is newer. A stale `AT_FDCWD` once made every
relative path look missing to `Files.isRegularFile`, and `javac` couldn't
find its own source files.

## What KOS's C library gained for it

(and its kernel: the loopback interface, `mmap` hints, `AT_HWCAP`)

All of these are in `userspace/libc` and useful beyond Java:

- `noexcept` on every libc declaration under C++ (`__KOS_NOTHROW`), as
  glibc does. HotSpot redeclares libc functions and needs the
  declarations to match.
- The `*at` functions (`at.c`): `openat`, `fstatat`, `unlinkat`,
  `renameat` and the rest, with `fstatat64`/`openat64`, which OpenJDK
  looks up with `dlsym`.
- `waitid`, `getline`/`getdelim`, `sigsetjmp`, `strsep`, `mkstemp`, the
  `fenv.h` functions, `sched_getaffinity`, `pthread_getcpuclockid` and
  `syscall()` (`gettid`, futexes). C99's remaining `math.h` functions with
  their `f` and `l` forms.
- `readlink("/proc/self/exe")`: the program's own path.
- `getauxval` (`sys/auxv.h`) with `AT_HWCAP`, `AT_HWCAP2` (`asm/hwcap.h`)
  and `AT_PAGESZ`.
- `NAN` and `INFINITY` are `float`s, as C says (C2 overloads on them).
- Headers for interfaces KOS doesn't have yet, whose functions fail
  cleanly: epoll, eventfd, inotify (ENOSYS); extended attributes
  (ENOTSUP); `setmntent` (no mount table). `fcntl`'s record locks
  succeed, but lock nothing.

## What doesn't work yet

- **G1, ZGC and Shenandoah**, and **JFR**. Parallel and Serial GC work.
- **No class data sharing (CDS)**, so startup loads every class from
  `lib/modules`.
- **`WatchService`** (inotify) and **file locks** that actually exclude
  anyone.
- **`SecureDirectoryStream`.** KOS can't open a folder as a descriptor
  (`fdopendir`), so the JDK uses paths instead.
- **Network interface details** (`NetworkInterface`'s addresses and MTU:
  the `SIOCGIF*` ioctls) and multicast.
- **Most other modules.** The other modules' native code (`java.desktop`,
  `jdk.management`, ...) isn't ported. Pure-Java modules can be added to
  `MODULES` in `build.sh`.
