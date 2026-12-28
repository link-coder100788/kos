#ifndef C_LINK_H
#define C_LINK_H

// The loaded objects of a dynamically linked program (posix.c): the
// program, then each library in load order. A static program has none.

#include <stddef.h>
#include <stdint.h>
#include "elf.h"

struct dl_phdr_info {
    Elf64_Addr dlpi_addr;          // what its addresses are relative to
    const char* dlpi_name;         // its path ("" for the program)
    const Elf64_Phdr* dlpi_phdr;   // its program headers
    Elf64_Half dlpi_phnum;
    unsigned long long dlpi_adds, dlpi_subs;
    size_t dlpi_tls_modid;
    void* dlpi_tls_data;
};

// Calls fn for each loaded object until it returns non-zero; returns that.
int dl_iterate_phdr(int (*fn)(struct dl_phdr_info* info, size_t size, void* data), void* data);

#endif // C_LINK_H
