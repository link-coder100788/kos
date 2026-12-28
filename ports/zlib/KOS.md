# zlib on KOS

zlib 1.3.1, from https://github.com/madler/zlib/releases/download/v1.3.1/zlib-1.3.1.tar.gz
(SHA-256 9a93b2b7dfdac77ceba5a558a580e74667dd6fede4585b91eefb60f03b72df23).
`src/` holds the library's sources, headers, LICENSE and README, unchanged;
the rest of the release (contrib, examples, tests, other platforms' build
files) is left out.

The Makefile builds it -fPIC with `-DHAVE_UNISTD_H -DHAVE_STDARG_H` into
`build/libz.dylib`, which goes on the disk as `/.kos/lib/libz.dylib` (the
`zlib` package), with `zlib.h` and `zconf.h` in `/.kos/include`. A command
links it by naming it in `CMD_LIBS_<name>` (see /bin/pkg).
