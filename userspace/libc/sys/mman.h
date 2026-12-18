#ifndef C_SYS_MMAN_H
#define C_SYS_MMAN_H

// Memory mappings (posix.c). Every mapping is anonymous memory in its own
// region of the program's address space (60 GiB of room, between the heap
// and the stack), and its pages are only given memory when first touched,
// so reserving a big range is cheap. A file mapping is a private copy of
// the file read in at mmap (MAP_SHARED writes never reach the file).
//
// Protection is simpler than on Unix: an untouched page of a PROT_NONE
// region faults (the program is ended, as for any bad address), but every
// page that has been touched can be read and written, whatever mprotect
// says later, and PROT_EXEC pages can run code.

#include "sys/types.h"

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
void* mmap(void* addr, size_t len, int prot, int flags, int fd, off_t offset);
// Unmaps addr..addr+len (page-aligned addr), freeing its memory. 0, or -1.
int munmap(void* addr, size_t len);
// Changes the protection of addr..addr+len (see above). 0, or -1 with
// ENOMEM if part of it isn't mapped.
int mprotect(void* addr, size_t len, int prot);
// MADV_DONTNEED and MADV_FREE free the pages; other advice is ignored.
int madvise(void* addr, size_t len, int advice);
int posix_madvise(void* addr, size_t len, int advice);
// Nothing to do: 0.
int msync(void* addr, size_t len, int flags);
int mlock(const void* addr, size_t len);
int munlock(const void* addr, size_t len);

#endif //C_SYS_MMAN_H
