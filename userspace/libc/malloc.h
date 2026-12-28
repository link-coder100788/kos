#ifndef C_MALLOC_H
#define C_MALLOC_H

// glibc's malloc extras (linux.c), as far as KOS's allocator (the kernel
// keeps each program's heap) can answer them.

#include "__kos_c.h"
__KOS_BEGIN_C

__KOS_END_C
#include <stddef.h>
#include "stdlib.h"
__KOS_BEGIN_C

struct mallinfo {
    int arena, ordblks, smblks, hblks, hblkhd, usmblks, fsmblks, uordblks, fordblks, keepcost;
};
struct mallinfo2 {
    size_t arena, ordblks, smblks, hblks, hblkhd, usmblks, fsmblks, uordblks, fordblks, keepcost;
};
// arena: the heap's size; uordblks: in use; fordblks: free.
struct mallinfo mallinfo(void) __KOS_NOTHROW;
struct mallinfo2 mallinfo2(void) __KOS_NOTHROW;
// Freed pages already go back to the kernel: 0 (nothing more to give).
int malloc_trim(size_t pad) __KOS_NOTHROW;
// How big the block at p is (mem_size).
size_t malloc_usable_size(void* p) __KOS_NOTHROW;

__KOS_END_C
#endif // C_MALLOC_H
