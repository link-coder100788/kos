#!/bin/bash
# Builds tools/qemu for the browser: qemu-system-aarch64 as WebAssembly,
# with the wasm64 TCG backend (a JIT that turns guest code into Wasm).
#
# It follows tools/qemu/tests/docker/dockerfiles/emsdk-wasm64-cross.docker,
# natively on the Mac instead of in Docker: Emscripten (emsdk), then zlib,
# libffi, pixman and glib cross-built for wasm64, then QEMU. Each step
# leaves a stamp in build/qemu-web/stamps, so a rerun picks up where the
# last one stopped. Everything lands in build/qemu-web; the result is
# build/qemu-web/qemu/qemu-system-aarch64.{js,wasm}.
#
# Host tools: meson, ninja, pkg-config, autoconf, automake, libtool
# (Homebrew), python3, git, curl.
#
# JOBS (default 6) sets the parallel jobs; the whole thing runs at low
# priority so the Mac stays usable and cool.
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/../.." && pwd)
W=$ROOT/build/qemu-web
JOBS=${JOBS:-6}
EMSDK_VERSION=4.0.23
ZLIB_VERSION=1.3.2
GLIB_MINOR=2.84
GLIB_VERSION=$GLIB_MINOR.0
PIXMAN_VERSION=0.44.2
FFI_VERSION=v3.5.2

mkdir -p "$W/stamps" "$W/src"
step() { echo; echo "==== $(date '+%H:%M:%S') $*"; }
done_() { [ -e "$W/stamps/$1" ]; }
mark() { touch "$W/stamps/$1"; }

# ---- Emscripten -------------------------------------------------------------
if ! done_ emsdk; then
    step "emsdk $EMSDK_VERSION"
    [ -d "$W/emsdk" ] || git clone --depth 1 https://github.com/emscripten-core/emsdk "$W/emsdk"
    "$W/emsdk/emsdk" install "$EMSDK_VERSION"
    "$W/emsdk/emsdk" activate "$EMSDK_VERSION"
    mark emsdk
fi
# shellcheck disable=SC1091
EMSDK_QUIET=1 source "$W/emsdk/emsdk_env.sh"

export TARGET=$W/deps
mkdir -p "$TARGET/lib" "$TARGET/include"
export CPATH="$TARGET/include"
export PKG_CONFIG_PATH="$TARGET/lib/pkgconfig"
export EM_PKG_CONFIG_PATH="$PKG_CONFIG_PATH"
export CFLAGS="-O3 -pthread -DWASM_BIGINT -sMEMORY64=1"
export CXXFLAGS="$CFLAGS"
export LDFLAGS="-sWASM_BIGINT -sASYNCIFY=1 -L$TARGET/lib -sMEMORY64=1"

# Meson cross file for the libraries (glib adds a warning flag of its own).
cross_file() {
    local cflags=$1
    cat <<EOT
[host_machine]
system = 'emscripten'
cpu_family = 'wasm64'
cpu = 'wasm64'
endian = 'little'

[binaries]
c = 'emcc'
cpp = 'em++'
ar = 'emar'
ranlib = 'emranlib'
pkgconfig = ['pkg-config', '--static']

[built-in options]
c_args = [$(printf "'%s', " $cflags | sed 's/, $//')]
cpp_args = [$(printf "'%s', " $cflags | sed 's/, $//')]
objc_args = [$(printf "'%s', " $cflags | sed 's/, $//')]
c_link_args = [$(printf "'%s', " $LDFLAGS | sed 's/, $//')]
cpp_link_args = [$(printf "'%s', " $LDFLAGS | sed 's/, $//')]
EOT
}

# ---- zlib -------------------------------------------------------------------
if ! done_ zlib; then
    step "zlib $ZLIB_VERSION"
    rm -rf "$W/src/zlib" && mkdir -p "$W/src/zlib"
    curl -fLs "https://github.com/madler/zlib/releases/download/v$ZLIB_VERSION/zlib-$ZLIB_VERSION.tar.xz" \
        | tar xJC "$W/src/zlib" --strip-components=1
    # zlib's configure sees macOS and archives with Apple's libtool, whose
    # archives wasm-ld can't read: use Emscripten's archiver instead.
    (cd "$W/src/zlib" && emconfigure ./configure --prefix="$TARGET" --static \
        && emmake make install -j"$JOBS" AR=emar ARFLAGS=rcs RANLIB=emranlib)
    mark zlib
fi

# ---- libffi -----------------------------------------------------------------
if ! done_ libffi; then
    step "libffi $FFI_VERSION"
    rm -rf "$W/src/libffi"
    git clone --depth 1 --branch "$FFI_VERSION" https://github.com/libffi/libffi "$W/src/libffi"
    (cd "$W/src/libffi" && autoreconf -fiv \
        && emconfigure ./configure --host=wasm64-unknown-linux --prefix="$TARGET" --enable-static \
            --disable-shared --disable-dependency-tracking --disable-builddir \
            --disable-multi-os-directory --disable-raw-api --disable-docs \
        && emmake make install SUBDIRS='include' -j"$JOBS")
    mark libffi
fi

# ---- pixman -----------------------------------------------------------------
if ! done_ pixman; then
    step "pixman $PIXMAN_VERSION"
    rm -rf "$W/src/pixman"
    git clone --depth 1 --branch "pixman-$PIXMAN_VERSION" https://gitlab.freedesktop.org/pixman/pixman "$W/src/pixman"
    cross_file "$CFLAGS" > "$W/src/pixman.cross"
    (cd "$W/src/pixman" && meson setup _build --prefix="$TARGET" --cross-file="$W/src/pixman.cross" \
        --default-library=static --buildtype=release -Dtests=disabled -Ddemos=disabled \
        && meson install -C _build)
    mark pixman
fi

# ---- glib -------------------------------------------------------------------
if ! done_ glib; then
    step "glib $GLIB_VERSION"
    # glib wants res_query, which Emscripten lacks: a stub that always fails.
    mkdir -p "$W/src/stub"
    cat > "$W/src/stub/res_query.c" <<'EOT'
#include <netdb.h>
int res_query(const char *name, int class, int type, unsigned char *dest, int len)
{
    h_errno = HOST_NOT_FOUND;
    return -1;
}
EOT
    emcc $CFLAGS -c "$W/src/stub/res_query.c" -fPIC -o "$W/src/stub/libresolv.o"
    emar rcs "$TARGET/lib/libresolv.a" "$W/src/stub/libresolv.o"

    rm -rf "$W/src/glib" && mkdir -p "$W/src/glib"
    curl -fLs "https://download.gnome.org/sources/glib/$GLIB_MINOR/glib-$GLIB_VERSION.tar.xz" \
        | tar xJC "$W/src/glib" --strip-components=1
    cross_file "$CFLAGS -Wno-incompatible-function-pointer-types" > "$W/src/glib.cross"
    (cd "$W/src/glib" && meson setup _build --prefix="$TARGET" --cross-file="$W/src/glib.cross" \
        --default-library=static --buildtype=release --force-fallback-for=pcre2 \
        -Dselinux=disabled -Dxattr=false -Dlibmount=disabled -Dnls=disabled \
        -Dtests=false -Dglib_debug=disabled -Dglib_assert=false -Dglib_checks=false \
        && sed -i '' -E '/#define HAVE_POSIX_SPAWN 1/d; /#define HAVE_PTHREAD_GETNAME_NP 1/d' _build/config.h \
        && meson install -C _build)
    mark glib
fi

# ---- QEMU -------------------------------------------------------------------
# --enable-wasm64-32bit-address-limit: 64-bit code in a 32-bit memory
# (Emscripten's -sMEMORY64=2), which every browser can run, Safari too.
# MEMORY64=1 instead: full 64-bit memory (Chrome and Firefox only), in
# build/qemu-web/qemu64.
QEMU_DIR=$W/qemu
ADDRESS_LIMIT=--enable-wasm64-32bit-address-limit
if [ "${MEMORY64:-2}" = 1 ]; then
    QEMU_DIR=$W/qemu64
    ADDRESS_LIMIT=--disable-wasm64-32bit-address-limit
fi
step "qemu-system-aarch64 in $QEMU_DIR"
mkdir -p "$QEMU_DIR"
cd "$QEMU_DIR"
if [ ! -e build.ninja ]; then
    emconfigure "$ROOT/tools/qemu/configure" --disable-docs --target-list=aarch64-softmmu \
        --static --cpu=wasm64 $ADDRESS_LIMIT --disable-tools \
        || { cat config.log meson-logs/meson-log.txt 2>/dev/null | tail -60; exit 1; }
fi
ninja -j"$JOBS" qemu-system-aarch64.js
ls -la qemu-system-aarch64.*
step "done"
