#!/bin/sh
# Builds OpenJDK for KOS and lays it out for the disk (`make openjdk` runs
# this; see KOS.md). Each step is skipped if it's already done, so running
# it again only rebuilds what changed.
#
#   build/openjdk/jdk27u-jdk-<vsn>-ga/  the source, patched
#   build/openjdk/out/                  OpenJDK's build (configured here)
#   build/openjdk/disk/jdk/             /jdk on KOS's disk: java.base only
#   build/openjdk/disk/jdk/demo/       JavaDemo (JavaDemo.java), for the tests
#   build/openjdk/disk/bin/java.elf     /bin/java
#
# HotSpot (the Zero interpreter) and java.base's native libraries are
# cross-compiled; the Java classes are compiled with this computer's JDK,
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

PORT=$(cd "$(dirname "$0")" && pwd)
KOS=$(cd "$PORT/../.." && pwd)
OUT=$KOS/build/openjdk
SRC=$OUT/jdk27u-jdk-$JDK_VSN-ga
BUILD=$OUT/out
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
    (cd "$BUILD" && "$PORT/configure-kos.sh" "$SRC" "$HOST_JDK" > "$OUT/configure.log" 2>&1) \
        || die "configure failed: see $OUT/configure.log"
    touch "$BUILD/.kos-configured"
fi

say "building HotSpot and java.base with $JOBS jobs at low priority (log: $OUT/java.base.log)"
(cd "$BUILD" && quiet "$GMAKE" java.base JOBS="$JOBS" > "$OUT/java.base.log" 2>&1) \
    || die "building java.base failed: see $OUT/java.base.log"

# ---- the runtime image -------------------------------------------------------------

# A java.base module from the build, which this computer's jlink links
# into an image. jlink only links a java.base from its own build (the
# build string in release.txt): it's the same release, so it gets this
# computer's string.
say "linking /jdk"
rm -rf "$OUT/classes" "$OUT/jmods" "$OUT/host-release"
rsync -a --exclude='_the.*' "$BUILD/jdk/modules/java.base/" "$OUT/classes/"
"$HOST_JDK/bin/jimage" extract --dir "$OUT/host-release" --include 'regex:.*/release\.txt' "$HOST_JDK/lib/modules"
cp "$OUT/host-release/java.base/jdk/internal/misc/resources/release.txt" "$OUT/classes/jdk/internal/misc/resources/release.txt"
mkdir -p "$OUT/jmods"
"$HOST_JDK/bin/jmod" create --class-path "$OUT/classes" \
    --libs "$BUILD/support/modules_libs/java.base" \
    --cmds "$BUILD/support/modules_cmds/java.base" \
    --config "$BUILD/support/modules_conf/java.base" \
    --target-platform linux-aarch64 --module-version "$JDK_VSN" "$OUT/jmods/java.base.jmod"
rm -rf "$DISK"
mkdir -p "$DISK/bin"
"$HOST_JDK/bin/jlink" --module-path "$OUT/jmods" --add-modules java.base --output "$DISK/jdk" \
    --strip-debug --no-header-files --no-man-pages
# The build's bookkeeping, which jmod picked up with the libraries.
rm -f "$DISK"/jdk/lib/_the.*

say "compiling /jdk/demo"
mkdir -p "$DISK/jdk/demo"
"$HOST_JDK/bin/javac" --release "${JDK_VSN%%.*}" -d "$DISK/jdk/demo" "$PORT/JavaDemo.java"

say "building /bin/java"
"$PORT/kos-cc" -O2 -o "$DISK/bin/java.elf" "$PORT/java.c"
rust-objcopy --strip-debug "$DISK/bin/java.elf"

du -sh "$DISK/jdk" | sed 's/^/== \/jdk: /'
