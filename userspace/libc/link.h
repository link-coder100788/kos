#ifndef C_LINK_H
#define C_LINK_H

#include "__kos_c.h"
__KOS_BEGIN_C

// The loaded objects of a dynamically linked program (posix.c): the
// program, then each library in load order. A static program has none.

__KOS_END_C
#include <stddef.h>
__KOS_BEGIN_C
__KOS_END_C
#include <stdint.h>
__KOS_BEGIN_C
__KOS_END_C
#include "elf.h"
__KOS_BEGIN_C

// ElfW(Phdr) is Elf64_Phdr: KOS is 64-bit only.
#define ElfW(type) Elf64_##type

struct dl_phdr_info {
    Elf64_Addr dlpi_addr;          // what its addresses are relative to
    const char* dlpi_name;         // its path ("" for the program)
    const Elf64_Phdr* dlpi_phdr;   // its program headers
    Elf64_Half dlpi_phnum;
    unsigned long long dlpi_adds, dlpi_subs;
    size_t dlpi_tls_modid;
    void* dlpi_tls_data;
};

// A loaded object, as dlinfo(RTLD_DI_LINKMAP) gives it (glibc's layout).
struct link_map {
    Elf64_Addr l_addr;          // what its addresses are relative to
    char* l_name;               // its path
    Elf64_Dyn* l_ld;            // its dynamic section
    struct link_map* l_next;    // the next object loaded, and the one before
    struct link_map* l_prev;
};

// Calls fn for each loaded object until it returns non-zero; returns that.
int dl_iterate_phdr(int (*fn)(struct dl_phdr_info* info, size_t size, void* data), void* data) __KOS_NOTHROW;

__KOS_END_C
#endif // C_LINK_H
