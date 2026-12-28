#ifndef C_SYS_SHM_H
#define C_SYS_SHM_H

#include "../__kos_c.h"
__KOS_BEGIN_C

// System V shared memory (linux.c). KOS has none: shmget fails with
// ENOSYS, as do the rest. (mmap's MAP_SHARED isn't shared either.)

__KOS_END_C
#include "ipc.h"
#include <stddef.h>
__KOS_BEGIN_C

#define SHM_RDONLY 010000
#define SHM_HUGETLB 04000
#define SHM_NORESERVE 010000

struct shmid_ds {
    size_t shm_segsz;
    pid_t shm_cpid;
    pid_t shm_lpid;
    unsigned long shm_nattch;
};

int shmget(key_t key, size_t size, int flags) __KOS_NOTHROW;
void* shmat(int id, const void* addr, int flags) __KOS_NOTHROW;
int shmdt(const void* addr) __KOS_NOTHROW;
int shmctl(int id, int cmd, struct shmid_ds* buf) __KOS_NOTHROW;

__KOS_END_C
#endif // C_SYS_SHM_H
