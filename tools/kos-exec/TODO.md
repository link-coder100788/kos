# kos-exec: TODO

Works: boot a scratch copy, root login on serial, `bg sshd`, run the
command or `--script` over ssh, poweroff, exit with its status.

## Next
- [ ] **Panics**: pipe the `#NN 0x…` lines to
      `cargo run -q --release -p kos-backtracer -- target/aarch64-unknown-none/release/kos-kernel`
      (Panic.scala); print raw lines if that fails. Exit 126.
- [ ] **`--fresh`**: `kos-mkdisk <img> 64` (bigger with OTP/JDK, see
      `DISK_MIB`), `kos-pkg install --image <img> --repo build/repo --all`,
      then answer first boot: `new password for root: `, `again: `,
      `your user name: `, `new password for <user>: `, `again: `
      (see tools/web/provision.py). Defaults kos/kos/kos.
- [ ] **Options.parse**: return `Either`; a flag with no value
      (`--disk` last) crashes, bad values silently become defaults.
- [ ] **Tests**: ConsoleTest with piped streams (split match, timeout,
      EOF, panic, consumed prompt not matched twice).
- [ ] **Wrapper**: `tools/kos-exec/kos-exec` shell script around `scala-cli run`.
- [ ] **Integration**: `make exec CMD='…'`, a Test option in quicksilver.sh,
      a README section.

## Small fixes
- [ ] Drop `updateMetadata()`: scratch dirs don't need the counter.
- [ ] Close the `--script` file's InputStream.
- [ ] Commands exiting 124–126 look like kos-exec's own codes.
- [ ] `cp -c` (APFS clone) instead of `Files.copy`: instant disk copy.

## Checks
`echo hello` → 0 · `exit 3` → 3 · `echo oops >&2` → stderr only ·
`echo abc | kos-exec 'wc -c'` → 4 · `--timeout 5 'sleep 100'` → 124 ·
wrong password → 125 · `--disk nope.img` → 125 · erl / java run ·
works while `make run` uses disk.img · two at once.

## Later
`--gui --screenshot` (QMP `screendump`), `--put` (kos-mkdisk --put),
keep one KOS running between commands.
