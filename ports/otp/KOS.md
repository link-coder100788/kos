# Erlang/OTP on KOS

Erlang/OTP 29.2 from
<https://github.com/erlang/otp/releases/download/OTP-29.2/otp_src_29.2.tar.gz>
(sha256 `b5d2a40c3503c0f2e930e69eb349b50cdf6a52dbcbc56c7efc8c0942dd27d0b1`,
the one in the release's `SHA256.txt`). OTP is Apache-2.0 licensed. The
source isn't kept in this repository: it's about 100 MB. The build
downloads it into `build/otp/`.

## What is built where

Everything is compiled on the Mac; nothing is compiled inside KOS.

- **The runtime (erts).** `beam.smp`, `erlexec` and the small tools are
  cross-compiled with clang against KOS's C library. `beam.smp` is the
  JIT flavour (BeamAsm, `--enable-jit`): it compiles each module to
  AArch64 code as it loads. See "The JIT" below.
- **The Erlang code (`.beam` files).** These are the same on every
  machine, so they come from an Erlang of the **same release** on the Mac
  (Homebrew's `erlang`, 29.2). OTP's cross-build also uses that Erlang in
  place of building its own bootstrap system, so no Erlang code is
  compiled for the port.
- **Elixir.** Its `.beam` files come from the Mac's Elixir too
  (Homebrew's `elixir`, built for OTP 29) and go to `/otp/elixir/lib`:
  `elixir`, `eex`, `logger`, `iex`, `ex_unit` and `mix`. Without Elixir on
  the Mac, `make otp` lays out Erlang only.

## Files here

| File | What it is |
|---|---|
| `kos-clang` | The C compiler the OTP build uses: clang for aarch64 with KOS's libc. Its headers come in with `-isystem`, after OTP's own folders, because erts has a `sys.h` of its own. It links a static PIE like `make user` does. It defines `__KOS__`, and `KOS_STANDARD_HEADERS`, which keeps KOS's `sys.h` out of `stdlib.h`. |
| `configure-kos.sh` | Runs OTP's `configure` for KOS: the JIT, `poll` (no epoll or kqueue), no dynamic loading, no crypto or ssl, and the answers configure can't find out by running a test on the Mac. The archiver is `rust-ar`, because macOS's `ar` writes archives lld can't read. |
| `kos-clang++` | The C++ compiler, for the JIT (BeamAsm and asmjit are C++17): clang++ with libc++'s headers (`make cxx`) and KOS's libc, linking `build/libc++.a` (libc++, libc++abi and libunwind in one static archive). It defines `ASMJIT_NO_DUAL_MAPPING` (see "The JIT"). |
| `kos_cmd.erl` | Runs commands written in Elixir. `/bin/<name>.beams` is every module of `userspace/cmd/<name>.ex`, packed by `elixir_cmd.exs`. The loader starts it as `/bin/elixir --run-beams <file> <args>`, and `kos_cmd` loads the modules, starts Elixir and calls `main/1`. It goes in `/otp/lib/kos_cmd`. |
| `elixir_cmd.exs` | `make disk` runs it on the Mac for each Elixir command. It compiles the command and packs its modules as `[{Module, Beam}]` in Erlang's term format. |

## Building and running it

    make otp     # cross-builds erts and lays out build/otp/disk (about a minute
                 # on an Apple Silicon Mac, at low priority, OTP_JOBS=4 jobs)
    make disk    # now 128 MiB, with /otp and /bin/erl on it

It needs GNU make 4 (`brew install make`): macOS's own make 3.81 can spin
forever in the emulator's makefile. It also needs this computer's Erlang to be OTP 29.2
(`brew install erlang`), and rust-ar. `ports/otp/build.sh` checks all
three, then does each step only if it isn't done yet:

1. Download and check the source.
2. Unpack it (and apply `patches/*.patch`, if there are any: there are none now).
3. Configure.
4. Build `erl_interface` and the emulator.
5. Lay out `/otp`: `beam.smp.elf`, `erl_child_setup.elf`, the boot files, and the `kernel`, `stdlib` and `compiler` applications from this computer's Erlang.
6. Build `/bin/erl`.

OTP's makefiles don't know about KOS's `libc.a`, so the script relinks
when `libc.a` is newer than `beam.smp`. `make clean-otp` removes it all.

In KOS's shell (arguments are split on spaces, and quotes are passed
as they are, so write the expression without spaces):

    erl -noshell -eval io:format("hello~n"),halt().
    elixir -e IO.puts(Enum.sum(1..10))
    iex

(They're plain `.elf` files in `/bin`, which the shell runs by name.)

`/bin/erl`, `/bin/elixir` and `/bin/iex` are one C program,
`launchers/erl.c`, built three ways. It stands in for OTP's `erl` shell
script and erlexec, and for Elixir's `elixir` and `iex` scripts. It sets
`ROOTDIR`, `BINDIR`, `EMU` and `PROGNAME`, then runs:

    /otp/erts-<vsn>/bin/beam.smp.elf <+flags> -- -root /otp -bindir ... -progname erl -- -home $HOME -- <erl args> -- [-- -extra <args>]

For Elixir, the Erlang arguments are `-noshell -elixir_root
/otp/elixir/lib -pa /otp/elixir/lib/elixir/ebin` plus `-s elixir
start_cli` (`elixir`) or `-user elixir` (`iex`, whose extra arguments start
`--no-halt +iex`). The command line you give goes after `-extra`.

`erl` on its own starts the shell, and `iex` Elixir's, both with line
editing and history (arrow keys, Home/End, Backspace and Delete, Ctrl+A/E,
Up for the last line): Erlang puts the console in raw mode with termios
and draws the line with ANSI escape codes, which the serial console and
the Terminal window both follow. erts is configured `--with-termcap
TERMCAP_LIB=-lc`: the curses calls it uses (`setupterm`, `tigetstr`,
`tparm`, `tputs`...) are KOS's libc's (`term.h`, `terminfo.c`), which
describe the console. With stdin not the console, or `TERM=dumb`, Erlang
falls back to its old shell, which reads plain lines. Erlang assumes 80
columns, so lines longer than that wrap badly. `gen_tcp` works over KOS's
sockets.

Under QEMU's emulation, Erlang boots in about 12 seconds and Elixir in
about 60, since Elixir loads many more modules. `test_elixir_runs` and `test_iex`
check Elixir and its shell. `test_erlang_runs`
checks processes, bignums, floats, timers and the scheduler count (2: the
program cores).

## The JIT

`beam.smp` is BeamAsm, the JIT flavour (`erlang:system_info(emu_flavor)`
is `jit`; `test_erlang_runs` checks it). It turns each module's BEAM
code into AArch64 machine code as it's loaded, with asmjit, so Erlang
code runs about three times faster than the interpreter: a benchmark of
calls and arithmetic loops under hvf took 3 ms and 18 ms against the
interpreter's 8 and 55 (sorting, which is mostly C, 85 against 105). The price
is start-up: compiling every module it loads makes `erl` and `elixir` start in
about 0.65 s instead of 0.45 s under hvf.

What it needs from KOS:

- **Memory that is writable and executable.** asmjit prefers two
  mappings of the same memory, one writable and one executable, made by
  mapping a file `MAP_SHARED` twice. KOS's file mappings are copy-on-write,
  so the two wouldn't stay the same: `kos-clang++` defines
  `ASMJIT_NO_DUAL_MAPPING`, and the JIT writes its code straight into one
  read-write-execute anonymous mapping (as `+JMsingle true` does on
  Linux). KOS allows those (WXN is off).
- **Cache maintenance from user mode.** After writing code, BEAM cleans
  the data cache and invalidates the instruction cache itself (`dc cvau`,
  `ic ivau`, reading the line sizes from `CTR_EL0`), then has every
  scheduler thread run `isb`. KOS sets `SCTLR_EL1.UCI` and `UCT` so EL0 may.
- **C++ constructors in a static program.** BEAM's JIT keeps tables in
  global `std::map`s. crt1's `_start` now runs `.init_array` for statically
  linked programs (dynamically linked ones get theirs from `ld.so`).
- `open64` and `ftruncate64`, the large-file names asmjit calls.

The interpreter can still be built from the same tree:
`gmake emulator FLAVOR=emu` in `build/otp/otp_src_29.2` gives
`bin/aarch64-unknown-elf/beam.emu`; put it on a disk as
`/otp/erts-<vsn>/bin/beam.smp.elf` to compare.

## What KOS's C library gained for it

- scanf
- `sinh` and the other hyperbolic functions, `erf`, `erfc`, `expm1`, `log1p`, `cbrt`, `lround`, `sqrtf`
- wide characters (`wchar.h`, UTF-8)
- `sigwait` (a new kernel call)
- `net/if.h`
- `utime.h`
- `memory.h`
- 128-bit division
- the stack protector
- `vsprintf`, `ctime`
- `syslog.h` (to stderr)
- the rest of POSIX's errno codes
- IPv6 address macros
- `posix_memalign` with big alignments (mmap)
- `sysconf` giving the program cores

Calls KOS can't do fail with the right `errno` instead of being missing: `fork`, `utime`, `dirfd`, `mkfifo`, and multicast joins.

What the kernel gained for it:

- `/dev/null`: erts opens it until it gets a descriptor of 3 or more.
- `open` errors that say why. A missing file had been `EIO`, which stopped
  the code loader from trying the next folder.
- `sigwait`.
- Blocked signals stay pending.
- A call giving the number of program cores.

## Not built yet

- Nothing else: `run_erl` and `to_erl` build now, but can't work, since KOS has no named pipes or pseudo-terminals.
- Ports to other programs work as on any Unix, with OTP unchanged: beam.smp forks and execs its forker, `erl_child_setup`, over a `socketpair`; for each `open_port({spawn, ...})`, `os:cmd` or Elixir `System.cmd`, beam sends it the port's pipes (SCM_RIGHTS), and it forks and runs the command with `/bin/sh -c` (dash, `ports/dash`). `test_erlang_ports` checks it. Until 2026-12-21 a patch turned the forker off, because KOS had no `fork`.
