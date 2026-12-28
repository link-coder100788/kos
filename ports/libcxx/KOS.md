# C++'s runtime on KOS

LLVM 21.1.8's C++ runtime, from the release's per-project tarballs
(https://github.com/llvm/llvm-project/releases/tag/llvmorg-21.1.8):

| Folder | From | SHA-256 of the tarball |
|---|---|---|
| `libcxx/` | libcxx-21.1.8.src.tar.xz | 6422a58a5c29b7f4fda224cfdc07842be8a208a61301bbba7a219116e3351809 |
| `libcxxabi/` | libcxxabi-21.1.8.src.tar.xz | 709c9a63bde1e36a80d8675becc38073b85f0fa1b4111e34542b885c9e1239da |
| `libunwind/` | libunwind-21.1.8.src.tar.xz | 03e8adc6c3bdde657dcaedc94886ea70d1f7d551d622fcd8a36a8300e5c36cbc |
| `llvm-libc/` | llvm-project-21.1.8.src.tar.xz (`libc/`) | 4633a23617fa31a3ea51242586ea7fb1da7140e426bd62fc164261fe036aa142 |

Only `include/`, `src/` and the licenses are kept (no tests, docs or
CMake files). `llvm-libc/` is the 113 headers of LLVM's own libc that
libc++'s `<charconv>` uses to parse floating-point numbers, and nothing else.

The sources are unchanged except for lines marked "KOS patch":

- `libcxx/src/filesystem/operations.cpp`: `remove_all` walks folders by
  path, as on Windows, since KOS has no directory descriptors (`openat`).

`kos/` holds what CMake would otherwise generate: `__config_site` (threads,
localization, filesystem, `random_device` and wide characters on;
`__KOS__` defined) and
`__assertion_handler`.

The Makefile (its "C++" section) builds three libraries, which go in
`/.kos/lib` (the `libc++` package):

- `libunwind.dylib`: unwinding for exceptions. It finds each loaded
  object's `.eh_frame_hdr` with `dl_iterate_phdr`, so programs and
  libraries are linked with `--eh-frame-hdr`.
- `libc++abi.dylib`: exceptions, RTTI, `operator new`/`delete`,
  thread-safe statics, the demangler.
- `libc++.dylib`: the standard library.

What KOS's C library gained for it: `extern "C"` in every header (`__kos_c.h`),
POSIX 2008's `locale_t` API with the one "C" locale (`locale.c`), `__cxa_atexit`
and `__dso_handle` (static destructors), the `__lttf2` family of `long double`
comparisons, `fseeko`/`ftello`, `fchmod`, `utimes`/`statvfs` (which say
ENOTSUP), `div`/`ldiv`/`lldiv`, `quick_exit`, `getentropy`, `strerror_r`,
`st_mtim`-style times in `struct stat`, `_POSIX_TIMERS`, and the rest of
`wchar.h` (`wide.c`: wide strings, `wcsto*`, `swprintf`/`wprintf` and the
`wscanf` family, wide I/O over UTF-8, `wcsftime`, `mbsnrtowcs`, the
`isw*_l` functions; `printf`'s `%ls`/`%lc`). The kernel gained
`/dev/urandom` (for `std::random_device`) and the open-file path call `fchmod`
uses. The dynamic linker learnt TLS relocations without a symbol
(libc++abi's per-thread exception state).
