#ifndef C_UTMPX_H
#define C_UTMPX_H

// Login records (linux.c). KOS doesn't keep them: getutxent finds none.

#include "__kos_c.h"
__KOS_BEGIN_C

__KOS_END_C
#include "sys/types.h"
#include "sys/time.h"
__KOS_BEGIN_C

#define EMPTY 0
#define BOOT_TIME 2
#define USER_PROCESS 7
#define DEAD_PROCESS 8

struct utmpx {
    short ut_type;
    pid_t ut_pid;
    char ut_line[32];
    char ut_id[4];
    char ut_user[32];
    char ut_host[256];
    struct timeval ut_tv;
};

void setutxent(void) __KOS_NOTHROW;
struct utmpx* getutxent(void) __KOS_NOTHROW;
void endutxent(void) __KOS_NOTHROW;

__KOS_END_C
#endif // C_UTMPX_H
