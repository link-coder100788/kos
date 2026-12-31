#!/bin/sh
# Builds Erlang/OTP for KOS and lays it out for the disk (`make otp` runs
# this; see KOS.md). Each step is skipped if it's already done, so running
# it again only rebuilds what changed.
#
#   build/otp/otp_src_<vsn>/       the source, patched and configured
#   build/otp/disk/otp/            /otp on KOS's disk
#   build/otp/disk/bin/erl.elf     /bin/erl (and elixir.elf, iex.elf)
#
# The runtime (erts) is cross-compiled here. Everything else, the .beam
# files and boot files, is copied from this computer's Erlang, which must
# be the same release, and Elixir's from this computer's Elixir (if it has
# one, built for the same OTP release) into /otp/elixir/lib.
#
# Compiling runs at low priority (nice, and macOS's utility QoS, which
# favours the efficiency cores) with OTP_JOBS jobs (4 unless set), to keep
# the computer cool.
set -e

OTP_VSN=29.2
OTP_SHA256=b5d2a40c3503c0f2e930e69eb349b50cdf6a52dbcbc56c7efc8c0942dd27d0b1
OTP_URL=https://github.com/erlang/otp/releases/download/OTP-$OTP_VSN/otp_src_$OTP_VSN.tar.gz
# The applications /otp gets, from this computer's Erlang, and Elixir's.
APPS="kernel stdlib compiler"
ELIXIR_APPS="elixir eex logger iex ex_unit mix"
JOBS=${OTP_JOBS:-4}

PORT=$(cd "$(dirname "$0")" && pwd)
KOS=$(cd "$PORT/../.." && pwd)
OUT=$KOS/build/otp
SRC=$OUT/otp_src_$OTP_VSN
DISK=$OUT/disk

say() { printf '== %s\n' "$*"; }
die() { printf 'otp: %s\n' "$*" >&2; exit 1; }

quiet() {
    if command -v taskpolicy >/dev/null; then
        taskpolicy -c utility nice -n 15 "$@"
    else
        nice -n 15 "$@"
    fi
}

# ---- what's needed on this computer ------------------------------------------

GMAKE=
for m in gmake /opt/homebrew/opt/make/libexec/gnubin/make make; do
    if command -v "$m" >/dev/null && "$m" --version 2>/dev/null | head -1 | grep -q "GNU Make [4-9]"; then
        GMAKE=$(command -v "$m")
        break
    fi
done
[ -n "$GMAKE" ] || die "needs GNU make 4 or later (brew install make): macOS's make 3.81 hangs building erts"

command -v erl >/dev/null || die "needs Erlang/OTP $OTP_VSN on this computer (brew install erlang)"
HOST_ROOT=$(erl -noshell -eval 'io:put_chars(code:root_dir()), halt().')
HOST_VSN=$(cat "$HOST_ROOT/releases/${OTP_VSN%%.*}/OTP_VERSION" 2>/dev/null || true)
[ "$HOST_VSN" = "$OTP_VSN" ] || die "this computer's Erlang is ${HOST_VSN:-not OTP ${OTP_VSN%%.*}}, but the port is $OTP_VSN: its .beam files must match"
command -v rust-ar >/dev/null || die "needs rust-ar (cargo install cargo-binutils)"

# ---- the source ---------------------------------------------------------------

mkdir -p "$OUT"
TARBALL=$OUT/otp_src_$OTP_VSN.tar.gz
if [ ! -f "$TARBALL" ]; then
    say "downloading OTP $OTP_VSN"
    curl -sSLf -o "$TARBALL.part" "$OTP_URL"
    mv "$TARBALL.part" "$TARBALL"
fi
echo "$OTP_SHA256  $TARBALL" | shasum -a 256 -c - >/dev/null || die "$TARBALL doesn't match its sha256: delete it and run again"

if [ ! -f "$SRC/.kos-patched" ]; then
    say "unpacking and patching"
    # Finder can drop a .DS_Store into a folder while it's being deleted:
    # try twice.
    rm -rf "$SRC" 2>/dev/null || { sleep 1; rm -rf "$SRC"; }
    tar xzf "$TARBALL" -C "$OUT"
    for p in "$PORT"/patches/*.patch; do
        [ -f "$p" ] || continue
        (cd "$SRC" && patch -p1 -s < "$p")
    done
    touch "$SRC/.kos-patched"
fi

# ---- configure and build --------------------------------------------------------

# KOS's libc, which kos-clang links, and the static C++ runtime, which
# kos-clang++ links (for the JIT).
(cd "$KOS" && make -s libc build/libc++.a)

if [ ! -f "$SRC/.kos-configured" ] || [ "$PORT/configure-kos.sh" -nt "$SRC/.kos-configured" ]; then
    say "configuring (a few minutes of configure's own checks)"
    (cd "$SRC" && PATH="$(dirname "$GMAKE"):$PATH" "$PORT/configure-kos.sh" > "$OUT/configure.log" 2>&1) \
        || die "configure failed: see $OUT/configure.log"
    touch "$SRC/.kos-configured"
fi

# OTP's makefiles don't know about libc.a: relink everything when it changed.
if [ -f "$SRC/bin/aarch64-unknown-elf/beam.smp" ] && [ "$KOS/build/libc.a" -nt "$SRC/bin/aarch64-unknown-elf/beam.smp" ]; then
    rm -f "$SRC"/bin/aarch64-unknown-elf/*
fi

say "building erts with $JOBS jobs at low priority (log: $OUT/emulator.log)"
(cd "$SRC" && PATH="$(dirname "$GMAKE"):$PATH" quiet "$GMAKE" -j"$JOBS" erl_interface emulator > "$OUT/emulator.log" 2>&1) \
    || die "building erts failed: see $OUT/emulator.log"

ERTS_VSN=$(sed -n 's/^VSN *= *//p' "$SRC/erts/vsn.mk")
BEAM=$SRC/bin/aarch64-unknown-elf/beam.smp
[ -f "$BEAM" ] || die "no $BEAM after the build"

# ---- lay out /otp ------------------------------------------------------------------

say "laying out /otp"
rm -rf "$DISK"
mkdir -p "$DISK/otp/bin" "$DISK/otp/erts-$ERTS_VSN/bin" "$DISK/otp/lib" "$DISK/otp/releases" "$DISK/bin"
rust-objcopy --strip-debug "$BEAM" "$DISK/otp/erts-$ERTS_VSN/bin/beam.smp.elf"
# The forker: beam.smp forks and execs it, and it starts the programs
# ports run (open_port({spawn, ...}), os:cmd).
rust-objcopy --strip-debug "$SRC/bin/aarch64-unknown-elf/erl_child_setup" "$DISK/otp/erts-$ERTS_VSN/bin/erl_child_setup.elf"
# The boot files: init's default is $ROOT/bin/start.boot.
cp "$HOST_ROOT"/bin/*.boot "$DISK/otp/bin/"
cp -R "$HOST_ROOT/releases/${OTP_VSN%%.*}" "$DISK/otp/releases/"
for app in $APPS; do
    dir=$(cd "$HOST_ROOT/lib" && ls -d "$app"-* | head -1)
    [ -n "$dir" ] || die "this computer's Erlang has no $app"
    mkdir -p "$DISK/otp/lib/$dir"
    cp -R "$HOST_ROOT/lib/$dir/ebin" "$DISK/otp/lib/$dir/"
    # Some applications read files from priv at run time.
    [ -d "$HOST_ROOT/lib/$dir/priv" ] && cp -R "$HOST_ROOT/lib/$dir/priv" "$DISK/otp/lib/$dir/"
done
# The preloaded modules are inside beam.smp; erts' own ebin isn't needed.

LAUNCHERS="erl"
if command -v elixir >/dev/null; then
    ELIXIR_OTP=$(elixir -e 'IO.write(System.otp_release())' 2>/dev/null || true)
    [ "$ELIXIR_OTP" = "${OTP_VSN%%.*}" ] || die "this computer's Elixir runs on OTP ${ELIXIR_OTP:-?}, but the port is OTP ${OTP_VSN%%.*}: its .beam files might not load"
    ELIXIR_LIB=$(dirname "$(elixir -e 'IO.write(:code.lib_dir(:elixir))')")
    say "copying Elixir $(elixir -e 'IO.write(System.version())') from $ELIXIR_LIB"
    for app in $ELIXIR_APPS; do
        [ -d "$ELIXIR_LIB/$app/ebin" ] || die "this computer's Elixir has no $app"
        mkdir -p "$DISK/otp/elixir/lib/$app"
        cp -R "$ELIXIR_LIB/$app/ebin" "$DISK/otp/elixir/lib/$app/"
    done
    # The runner for commands written in Elixir (userspace/cmd/*.ex).
    mkdir -p "$DISK/otp/lib/kos_cmd/ebin"
    erlc -o "$DISK/otp/lib/kos_cmd/ebin" "$PORT/kos_cmd.erl"
    LAUNCHERS="erl elixir iex"
else
    say "no elixir on this computer: /otp gets Erlang only (brew install elixir for Elixir)"
fi

cd "$KOS"
for l in $LAUNCHERS; do
    say "building /bin/$l"
    mode=$(echo "$l" | tr a-z A-Z)
    "$PORT/kos-clang" -O2 -DERTS_VSN="\"$ERTS_VSN\"" -DLAUNCH="$mode" -o "$DISK/bin/$l.elf" "$PORT/launchers/erl.c"
    rust-objcopy --strip-debug "$DISK/bin/$l.elf"
done

du -sh "$DISK/otp" | sed 's/^/== \/otp: /'
