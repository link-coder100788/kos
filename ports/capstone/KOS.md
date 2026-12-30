# Capstone on KOS

Capstone 5.0.9, from https://github.com/capstone-engine/capstone/archive/refs/tags/5.0.9.tar.gz
(SHA-256 0619da31af08152600af95c481527ef6d756c0a8404fca7544a4fdf6dfc2c0f9).
Only what an AArch64-only build uses is kept, unchanged: `src/`'s core
(`cs.c`, `Mapping.c`, `MCInst.c`, `MCInstrDesc.c`, `MCRegisterInfo.c`,
`SStream.c`, `utils.c` and their headers), `src/arch/AArch64/`,
`src/include/capstone/`, LICENSE.TXT, LICENSE_LLVM.TXT and README.md.
`cs.c` includes every architecture's `arch/*/*Module.h`, so those small
headers are kept too, without the rest of their architectures.

The Makefile builds it with `CAPSTONE_HAS_ARM64` (no other architecture)
and `CAPSTONE_USE_SYS_DYN_MEM` (the C library's malloc) into
`build/libcapstone.dylib`, which goes on the disk as
`/.kos/lib/libcapstone.dylib`, with the headers in `/.kos/include/capstone`
(`#include <capstone/capstone.h>`). The `capstone` package holds them and
`/bin/disasm` (`userspace/cmd/disasm.c`), which links it through
`CMD_LIBS_disasm`.
