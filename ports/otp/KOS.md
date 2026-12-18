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
  cross-compiled with clang against KOS's C library. Only the interpreter
  is built (`--disable-jit`).
- **The Erlang code (`.beam` files).** These are the same on every
  machine, so they come from an Erlang of the **same release** on the Mac
  (Homebrew's `erlang`, 29.2). OTP's cross-build also uses that Erlang in
  place of building its own bootstrap system, so no Erlang code is
  compiled for the port.

## Files here

| File | What it is |
|---|---|
| `kos-clang` | The C compiler the OTP build uses: clang for aarch64 with KOS's libc. Its headers come in with `-isystem`, after OTP's own folders, because erts has a `sys.h` of its own. It links a static PIE like `make user` does. It defines `__KOS__`, and `KOS_STANDARD_HEADERS`, which keeps KOS's `sys.h` out of `stdlib.h`. |
| `configure-kos.sh` | Runs OTP's `configure` for KOS: the interpreter, `poll` (no epoll or kqueue), no dynamic loading, no crypto or ssl, and the answers configure can't find out by running a test on the Mac. The archiver is `rust-ar`, because macOS's `ar` writes archives lld can't read. |
| `patches/0001-kos-no-forker.patch` | KOS has no `fork` and can't pass descriptors over a socket, so OTP's forker (the helper that starts other programs for `open_port({spawn, ...})`) isn't started. Spawning a port fails with `enotsup` instead. |

## Building it (by hand, for now)

Use GNU make 4 (`brew install make`, then put
`/opt/homebrew/opt/make/libexec/gnubin` first on the PATH). macOS's own
make 3.81 can spin forever in the emulator's makefile.

    make libc
    cd build/otp && tar xzf otp_src_29.2.tar.gz && cd otp_src_29.2
    patch -p1 < ../../../ports/otp/patches/0001-kos-no-forker.patch
    ../../../ports/otp/configure-kos.sh
    make emulator

These are the steps the first build worked out. It got there in a tree
first configured with macOS's `ar` and with `--enable-static-nifs`, and
it needed two fixes:

- rebuilding `erts/lib_src`'s libraries with `rust-ar`;
- `make emulator STATIC_NIFS=no`.

The script now sets both, so a fresh tree shouldn't need either. That
hasn't been run from scratch yet; `make otp` will do it.

The result is `bin/aarch64-unknown-elf/beam.smp`: about 16 MB with debug
information, 4.3 MB stripped.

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

Calls KOS can't do fail with the right `errno` instead of being missing: `fork`, `utime`, `dirfd`, and multicast joins.

## Not built yet

- **`erl_call`** (part of `erl_interface`). It isn't needed to run Erlang.
- **`run_erl`**, which runs Erlang in the background on a pseudo-terminal. KOS has none.
