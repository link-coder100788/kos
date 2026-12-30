#!/bin/sh
# Builds OpenJDK for KOS and lays it out for the disk (`make openjdk` runs
# this; see KOS.md). Each step is skipped if it's already done, so running
# it again only rebuilds what changed.
#
#   build/openjdk/jdk27u-jdk-<vsn>-ga/  the source, patched
#   build/openjdk/out-<vm>/             OpenJDK's build (configured here) for
#                                       JDK_VM=server (the default) or zero
#   build/openjdk/disk/jdk/             /jdk on KOS's disk: java.base, javac and more (MODULES)
#   build/openjdk/disk/jdk/demo/       JavaDemo (JavaDemo.java), for the tests
#   build/openjdk/disk/bin/java.elf     /bin/java (and javac.elf)
#
# HotSpot (the Zero interpreter), java.base's native libraries and the
# launchers are cross-compiled; the Java classes (java.base's, and
# jdk.compiler's: javac) are compiled with this computer's JDK,
# which must be the same release (JDK_HOME, or Homebrew's openjdk). Its
# jlink then makes the runtime image from them.
#
# Compiling runs at low priority (nice, and macOS's utility QoS) with
# JDK_JOBS jobs (6 unless set). The first build takes a while (an hour or
# so): logs are in build/openjdk/*.log.
set -e

JDK_VSN=27.0.1.1
JDK_SHA256=024dd1810fd02991a02e9ca1f5f74f69b3e9c5f1d35e926bddea033704397bb0
JDK_URL=https://github.com/openjdk/jdk27u/archive/refs/tags/jdk-$JDK_VSN-ga.tar.gz
JOBS=${JDK_JOBS:-6}
# The VM: server (HotSpot's template interpreter and JITs) or zero (its
# portable interpreter). Each is built in its own folder.
VM=${JDK_VM:-server}
# The modules /jdk has: java.base; javac's (jdk.compiler and what it
# needs); and the libraries programs commonly use that are all Java (no
# native code to port): HttpClient (java.net.http), java.util.logging,
# XML, the JDBC API, JNDI, javax.script, the small HTTP server and Unsafe. Each module's own requirements must be
# here too (jlink says if one isn't). Only java.base has native code.
MODULES="java.base java.compiler jdk.internal.opt jdk.zipfs jdk.compiler
    java.net.http java.logging java.xml java.transaction.xa java.sql
    java.security.sasl java.naming java.scripting jdk.httpserver jdk.unsupported"
# The JDK's commands that get a /bin/<name> (see java.c).
TOOLS="java javac"

PORT=$(cd "$(dirname "$0")" && pwd)
KOS=$(cd "$PORT/../.." && pwd)
OUT=$KOS/build/openjdk
SRC=$OUT/jdk27u-jdk-$JDK_VSN-ga
BUILD=$OUT/out-$VM
DISK=$OUT/disk

say() { printf '== %s\n' "$*"; }
die() { printf 'openjdk: %s\n' "$*" >&2; exit 1; }

quiet() {
    if command -v taskpolicy >/dev/null; then
        taskpolicy -c utility nice -n 10 "$@"
    else
        nice -n 10 "$@"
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
[ -n "$GMAKE" ] || die "needs GNU make 4 or later (brew install make)"

HOST_JDK=${JDK_HOME:-/opt/homebrew/opt/openjdk/libexec/openjdk.jdk/Contents/Home}
[ -x "$HOST_JDK/bin/javac" ] || die "needs JDK $JDK_VSN on this computer (brew install openjdk, or set JDK_HOME)"
HOST_VSN=$(sed -n 's/^JAVA_VERSION="\(.*\)"/\1/p' "$HOST_JDK/release")
[ "$HOST_VSN" = "$JDK_VSN" ] || die "this computer's JDK ($HOST_JDK) is ${HOST_VSN:-?}, but the port is $JDK_VSN: it compiles the classes and runs jlink, so they must match"
for t in rust-ar rust-nm rust-objcopy rust-strip; do
    command -v $t >/dev/null || die "needs $t (cargo install cargo-binutils)"
done

# ---- the source ---------------------------------------------------------------

mkdir -p "$OUT"
TARBALL=$OUT/jdk27u-jdk-$JDK_VSN-ga.tar.gz
if [ ! -f "$TARBALL" ]; then
    say "downloading OpenJDK $JDK_VSN (120 MB)"
    curl -sSLf -o "$TARBALL.part" "$JDK_URL"
    mv "$TARBALL.part" "$TARBALL"
fi
echo "$JDK_SHA256  $TARBALL" | shasum -a 256 -c - >/dev/null || die "$TARBALL doesn't match its sha256: delete it and run again"

if [ ! -f "$SRC/.kos-patched" ]; then
    say "unpacking and patching"
    rm -rf "$SRC" 2>/dev/null || { sleep 1; rm -rf "$SRC"; }
    tar xzf "$TARBALL" -C "$OUT"
    for p in "$PORT"/patches/*.patch; do
        (cd "$SRC" && patch -p1 -s < "$p")
    done
    touch "$SRC/.kos-patched"
fi

# ---- configure and build --------------------------------------------------------

# What kos-cc compiles against and links: KOS's libc, libffi and C++.
(cd "$KOS" && make -s libc syslibs cxx)

if [ ! -f "$BUILD/.kos-configured" ] || [ "$PORT/configure-kos.sh" -nt "$BUILD/.kos-configured" ]; then
    say "configuring"
    mkdir -p "$BUILD"
    (cd "$BUILD" && "$PORT/configure-kos.sh" "$SRC" "$HOST_JDK" "$VM" > "$OUT/configure-$VM.log" 2>&1) \
        || die "configure failed: see $OUT/configure-$VM.log"
    touch "$BUILD/.kos-configured"
fi

# Constants Java reads from C headers (UnixConstants and the rest) are
# generated once, from KOS's headers, and OpenJDK's build doesn't notice
# when a header changes: make them again when any is newer.
GENSRC=$BUILD/support/gensrc/java.base
if [ -f "$GENSRC/sun/nio/fs/UnixConstants.java" ] && \
   [ -n "$(find "$KOS/userspace/libc" -name '*.h' -newer "$GENSRC/sun/nio/fs/UnixConstants.java" | head -1)" ]; then
    say "KOS's headers changed: generating java.base's constants again"
    # (Finder can drop a .DS_Store into a folder while it's being deleted:
    # try twice.)
    rm -rf "$GENSRC" "$BUILD/support/java.base" "$BUILD/jdk/modules/java.base" 2>/dev/null ||
        { sleep 1; rm -rf "$GENSRC" "$BUILD/support/java.base" "$BUILD/jdk/modules/java.base"; }
fi

say "building HotSpot ($VM) and the modules with $JOBS jobs at low priority (log: $OUT/build-$VM.log)"
(cd "$BUILD" && quiet "$GMAKE" $MODULES JOBS="$JOBS" > "$OUT/build-$VM.log" 2>&1) \
    || die "building the modules failed: see $OUT/build-$VM.log"

# ---- the runtime image -------------------------------------------------------------

# A .jmod for each module, from the build, which this computer's jlink links
# into an image. jlink only links a java.base from its own build (the
# build string in release.txt): it's the same release, so it gets this
# computer's string.
say "linking /jdk"
rm -rf "$OUT/classes" "$OUT/jmods" "$OUT/host-release"
mkdir -p "$OUT/jmods"
"$HOST_JDK/bin/jimage" extract --dir "$OUT/host-release" --include 'regex:.*/release\.txt' "$HOST_JDK/lib/modules"
for m in $MODULES; do
    # (Without Finder's .DS_Store files: jlink would take one for a class
    # in package "com" of every module that has one.)
    rsync -a --exclude='_the.*' --exclude='.DS_Store' "$BUILD/jdk/modules/$m/" "$OUT/classes/$m/"
    [ "$m" = java.base ] && cp "$OUT/host-release/java.base/jdk/internal/misc/resources/release.txt" \
        "$OUT/classes/java.base/jdk/internal/misc/resources/release.txt"
    set -- --class-path "$OUT/classes/$m"
    for part in libs cmds conf; do
        dir=$BUILD/support/modules_$part/$m
        [ -d "$dir" ] && set -- "$@" --$part "$dir"
    done
    "$HOST_JDK/bin/jmod" create "$@" --target-platform linux-aarch64 --module-version "$JDK_VSN" "$OUT/jmods/$m.jmod"
done
rm -rf "$DISK"
mkdir -p "$DISK/bin"
"$HOST_JDK/bin/jlink" --module-path "$OUT/jmods" --add-modules "$(echo $MODULES | tr ' ' ,)" --output "$DISK/jdk" \
    --strip-debug --no-header-files --no-man-pages
# The build's bookkeeping, which jmod picked up with the libraries.
rm -f "$DISK"/jdk/lib/_the.*

say "compiling /jdk/demo"
mkdir -p "$DISK/jdk/demo"
"$HOST_JDK/bin/javac" --release "${JDK_VSN%%.*}" -d "$DISK/jdk/demo" "$PORT/JavaDemo.java"

for tool in $TOOLS; do
    say "building /bin/$tool"
    "$PORT/kos-cc" -O2 -DTOOL="\"$tool\"" -o "$DISK/bin/$tool.elf" "$PORT/java.c"
    rust-objcopy --strip-debug "$DISK/bin/$tool.elf"
done

du -sh "$DISK/jdk" | sed 's/^/== \/jdk: /'
