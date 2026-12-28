# libffi on KOS

libffi 3.8.3, from https://github.com/libffi/libffi/releases/download/v3.8.3/libffi-3.8.3.tar.gz
(SHA-256 ec4eced49619165c5a18a66b00a0a501250e74eb1b0e7b6547c8beabf95a98e2).
Only what an AArch64 build uses is kept: `src/` (the common files and
`src/aarch64`), `include/`'s private headers, LICENSE and README.

`kos/` holds what configure would generate: `ffi.h` (from `ffi.h.in`,
target AARCH64) and `fficonfig.h`. The Makefile builds it, with `__KOS__`
defined, into `build/libffi.dylib`, which goes on the disk as
`/.kos/lib/libffi.dylib` with `ffi.h` and `ffitarget.h` in `/.kos/include`
(the `libffi` package).

One KOS patch, in `src/closures.c` (marked "KOS patch"): closures come from
mmap'd memory that's readable, writable and executable, 64 KiB at a time,
with freed ones reused, because KOS's heap isn't executable (Linux's
double-mapping and static-trampoline schemes need `/proc` and files to map
twice, which KOS hasn't got). libffi cleans and invalidates the caches over
each trampoline it writes (`__builtin___clear_cache`, in KOS's libc).

`/programs/ffi_demo` tries it: a variadic call (`snprintf`), mixed integer
and floating-point arguments, structs in and out, and a closure as
`qsort`'s comparison. OpenJDK's Zero interpreter, the next step toward a
JVM on KOS, calls native code through it.
