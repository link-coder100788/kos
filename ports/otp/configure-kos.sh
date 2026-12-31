#!/bin/sh
# Configures an unpacked OTP source tree (the current folder) to cross-build
# erts for KOS. Run by `make otp`. The Erlang on the PATH must be the same
# release (OTP checks), so it stands in for the bootstrap system. The
# archiver is rust-ar (llvm-ar): macOS's ar writes archives lld can't read.
# termcap is KOS's libc's (term.h, terminfo.c), for the line-editing
# shell: TERMCAP_LIB=-lc names it, and kos-clang drops the -lc again.
# The JIT (BeamAsm) is C++: kos-clang++ compiles it against libc++ and
# links build/libc++.a. KOS has no dual-mapped memory, so the JIT writes
# its code into one read-write-execute mapping (as +JMsingle true does).
set -e
PORT=$(cd "$(dirname "$0")" && pwd)
./configure \
    --host=aarch64-unknown-elf \
    --build="$(./make/autoconf/config.guess)" \
    --prefix=/otp \
    CC="$PORT/kos-clang" \
    CPP="$PORT/kos-clang -E" \
    CXX="$PORT/kos-clang++" \
    CXXCPP="$PORT/kos-clang++ -E" \
    LD="$PORT/kos-clang" \
    AR=rust-ar RANLIB="rust-ar s" \
    CFLAGS="-O2 -g" \
    --enable-jit \
    --disable-kernel-poll \
    --disable-dynamic-ssl-lib --without-ssl --without-crypto \
    --disable-esock --disable-sctp \
    --with-termcap TERMCAP_LIB=-lc \
    --without-dynamic-trace --disable-pgo \
    --enable-builtin-zlib --enable-builtin-zstd \
    --enable-static-drivers \
    --without-javac --without-jinterface --without-odbc --without-wx \
    --without-observer --without-debugger --without-et --without-megaco \
    --without-diameter --without-snmp --without-ssh --without-public_key \
    --without-eldap --without-ftp --without-tftp --without-reltool \
    --without-common_test \
    erl_xcomp_bigendian=no \
    erl_xcomp_double_middle_endian=no \
    erl_xcomp_poll=yes \
    erl_xcomp_kqueue=no \
    erl_xcomp_linux_nptl=no \
    erl_xcomp_linux_usable_sigaltstack=no \
    erl_xcomp_linux_usable_sigusrx=yes \
    erl_xcomp_putenv_copy=yes \
    erl_xcomp_reliable_fpe=no \
    erl_xcomp_posix_memalign=yes \
    erl_xcomp_after_morecore_hook=no \
    erl_xcomp_clock_gettime_cpu_time=no \
    erl_xcomp_getaddrinfo=yes \
    erl_xcomp_dlsym_brk_wrappers=no \
    "$@"
