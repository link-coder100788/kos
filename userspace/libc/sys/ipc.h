#ifndef C_SYS_IPC_H
#define C_SYS_IPC_H

// System V IPC's keys and flags (sys/shm.h has its shared memory, which
// KOS hasn't got).

#include "types.h"

typedef int key_t;

#define IPC_PRIVATE ((key_t)0)
#define IPC_CREAT 01000
#define IPC_EXCL 02000
#define IPC_NOWAIT 04000
#define IPC_RMID 0
#define IPC_SET 1
#define IPC_STAT 2

#endif // C_SYS_IPC_H
