# dash on KOS

dash 0.5.12 from
<https://git.kernel.org/pub/scm/utils/dash/dash.git/snapshot/dash-0.5.12.tar.gz>
(sha256 `0d632f6b945058d84809cac7805326775bd60cb4a316907d0bd4228ff7107154`):
`src/` as it comes, minus `src/Makefile.am`, and `COPYING` (BSD licence,
with some files GPL: see it). It is KOS's `/bin/sh`, which `system()`,
`popen()` and anything else that runs `sh -c` use.

Nothing in `src/` is changed for KOS. What's added:

- `kos/config.h`: what configure would have found, written by hand.
  `JOBS 0`: no job control yet (KOS has no process groups or `tcsetpgrp`),
  so no `fg`/`bg`. `SMALL`: no libedit, so no line editing beyond the
  console's own.
- `kos/gen/`: the C files dash's build generates (builtins, init, nodes,
  syntax, tokens, signames), made by `./generate.sh` on the Mac. Run it
  again after changing `src/` or `kos/config.h`. `signames.c` comes from
  KOS's `signal.h`, not the Mac's (whose signal numbers differ).

`make user` builds it into `/bin/sh` (Makefile, next to Lua). It runs on
fork and exec, as on any Unix. What it needed from the libc, added there:
`alloca.h`, `getopt.h`, `NAME_MAX`, `stpncpy`, `wait3`; and `stat`/`access`
of an extension-less name like `/bin/cat` look at the program
(`/bin/cat.elf.b64`...), so its PATH search finds KOS programs.

Tested by `test_dash` (kernel/src/test/user_mode.rs).
