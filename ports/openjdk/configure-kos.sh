#!/bin/sh
# Configures OpenJDK for KOS (build.sh runs it in build/openjdk/out): an
# aarch64 Linux cross-build, as far as OpenJDK's build knows, with kos-cc
# as the compiler (KOS's headers, libraries and dynamic linker), the Zero
# interpreter (no JIT yet), headless, and this computer's JDK (the same
# release) as both the boot JDK and the build JDK. KOS_TARGET=1 is what the
# "KOS patch" changes in OpenJDK's make files check for.
set -e
PORT=$(cd "$(dirname "$0")" && pwd)
KOS=$(cd "$PORT/../.." && pwd)
SRC=$1
HOST_JDK=$2
mkdir -p "$KOS/build/openjdk/kos-lib"
ln -sf ../../libffi.dylib "$KOS/build/openjdk/kos-lib/libffi.so"
KOS_TARGET=1 bash "$SRC/configure" \
    --openjdk-target=aarch64-unknown-linux-musl \
    --with-boot-jdk="$HOST_JDK" --with-build-jdk="$HOST_JDK" \
    --with-jvm-variants=zero --with-debug-level=release \
    --with-jvm-features=-g1gc,-shenandoahgc,-parallelgc \
    --enable-headless-only --with-native-debug-symbols=none --disable-warnings-as-errors \
    --with-libffi-include="$KOS/ports/libffi/kos" --with-libffi-lib="$KOS/build/openjdk/kos-lib" \
    --with-zlib=bundled --with-freetype=bundled --disable-cds-archive --enable-cds=no \
    --with-toolchain-type=clang --disable-precompiled-headers \
    CC="$PORT/kos-cc" CXX="$PORT/kos-c++" BUILD_CC=/usr/bin/clang BUILD_CXX=/usr/bin/clang++ \
    AR="$(command -v rust-ar)" NM="$(command -v rust-nm)" OBJCOPY="$(command -v rust-objcopy)" STRIP="$(command -v rust-strip)"
