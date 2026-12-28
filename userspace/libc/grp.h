#ifndef C_GRP_H
#define C_GRP_H

#include "__kos_c.h"
__KOS_BEGIN_C

// Groups (posix.c): KOS has none, so each user is a group of their own,
// with the same number and name.

__KOS_END_C
#include "sys/types.h"
__KOS_BEGIN_C

struct group {
    char* gr_name;
    char* gr_passwd;
    gid_t gr_gid;
    char** gr_mem;
};

struct group* getgrgid(gid_t gid);
struct group* getgrnam(const char* name);
int getgrgid_r(gid_t gid, struct group* gr, char* buf, size_t size, struct group** result) __KOS_NOTHROW;
int getgrnam_r(const char* name, struct group* gr, char* buf, size_t size, struct group** result) __KOS_NOTHROW;

__KOS_END_C
#endif //C_GRP_H
