#ifndef C_SYS_MMAN_H
#define C_SYS_MMAN_H

#include "../__kos_c.h"
__KOS_BEGIN_C

// Memory mappings (posix.c). Every mapping is anonymous memory in its own
// region of the program's address space (60 GiB of room, between the heap
// and the stack), and its pages are only given memory when first touched,
// so reserving a big range is cheap. A file mapping is a private copy of
// the file read in at mmap (MAP_SHARED writes never reach the file).
//
// Protection is as on Unix: a page of a PROT_NONE region can't be touched,
// a page without PROT_WRITE can't be written, and only PROT_EXEC pages can
// run code; mprotect changes pages already in use too. Breaking the rules
// is a SIGSEGV with si_code SEGV_ACCERR (see signal.h: a handler can deal
// with it), and a syscall handed such memory fails with EFAULT. PROT_EXEC
// alone can be read as well. A page can be writable and executable at
// once. After writing code to run, call __builtin___clear_cache on it.
//
// An address without MAP_FIXED is a hint, as on Linux: the mapping goes
// there if it's in the mmap area and nothing is there yet, else anywhere.

__KOS_END_C
#include "sys/types.h"
__KOS_BEGIN_C

#define PROT_NONE 0
#define PROT_READ 1
#define PROT_WRITE 2
#define PROT_EXEC 4

#define MAP_SHARED 0x01
#define MAP_PRIVATE 0x02
#define MAP_FIXED 0x10
#define MAP_ANONYMOUS 0x20
#define MAP_ANON MAP_ANONYMOUS
#define MAP_NORESERVE 0x4000   // (always so)
#define MAP_POPULATE 0x8000    // (ignored)
#define MAP_FAILED ((void*)-1)

#define MADV_NORMAL 0
#define MADV_RANDOM 1
#define MADV_SEQUENTIAL 2
#define MADV_WILLNEED 3
#define MADV_DONTNEED 4        // its pages read as zeros again, and their memory is freed
#define MADV_FREE 8            // the same as MADV_DONTNEED
#define POSIX_MADV_NORMAL MADV_NORMAL
#define POSIX_MADV_DONTNEED MADV_DONTNEED

#define MS_ASYNC 1
#define MS_INVALIDATE 2
#define MS_SYNC 4

// Maps len bytes (rounded up to whole 4 KiB pages) with protection prot:
// anonymous (MAP_ANONYMOUS, fd -1) memory reads as zeros; otherwise a copy
// of fd's file from offset. addr is a hint, or with MAP_FIXED the exact
// page-aligned address (replacing what was there). Returns the address, or
// MAP_FAILED with errno ENOMEM or EINVAL.
void* mmap(void* addr, size_t len, int prot, int flags, int fd, off_t offset) __KOS_NOTHROW;
// Unmaps addr..addr+len (page-aligned addr), freeing its memory. 0, or -1.
int munmap(void* addr, size_t len) __KOS_NOTHROW;
// Changes the protection of addr..addr+len (see above), touched pages
// included. 0, or -1 with ENOMEM if part of it isn't mapped by mmap.
int mprotect(void* addr, size_t len, int prot) __KOS_NOTHROW;
// MADV_DONTNEED and MADV_FREE free the pages; other advice is ignored.
int madvise(void* addr, size_t len, int advice) __KOS_NOTHROW;
// Which pages of addr..addr+len are in memory: KOS says all of them (a
// page not there yet is mapped when it's touched).
int mincore(void* addr, size_t len, unsigned char* vec) __KOS_NOTHROW;
int posix_madvise(void* addr, size_t len, int advice) __KOS_NOTHROW;
// Nothing to do: 0.
int msync(void* addr, size_t len, int flags) __KOS_NOTHROW;
int mlock(const void* addr, size_t len) __KOS_NOTHROW;
int munlock(const void* addr, size_t len) __KOS_NOTHROW;

// libc's own: the header before a block posix_memalign got from mmap
// (alignments above 16), which free() and mem_size() look for. KOS gives
// mmap addresses from 0x30_0000_0000 up to 0x3F_0000_0000, above the heap.
#define __KOS_MMAP_BASE 0x3000000000UL
#define __KOS_MMAP_LIMIT 0x3F00000000UL
#define __KOS_ALIGNED_MAGIC 0x6b6f73616c69676eUL
struct __kos_aligned {
    void* base;
    size_t total;
    size_t size;
    unsigned long magic;
};
// The header of p if posix_memalign made it with mmap, else NULL.
static inline struct __kos_aligned* __kos_aligned_header(void* p) {
    unsigned long a = (unsigned long)p;
    if (a < __KOS_MMAP_BASE + sizeof(struct __kos_aligned) || a >= __KOS_MMAP_LIMIT) return 0;
    struct __kos_aligned* h = (struct __kos_aligned*)p - 1;
    return h->magic == __KOS_ALIGNED_MAGIC ? h : 0;
}

__KOS_END_C
#endif //C_SYS_MMAN_H
