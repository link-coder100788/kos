#ifndef C_GRP_H
#define C_GRP_H

// Groups (posix.c): KOS has none, so each user is a group of their own,
// with the same number and name.

#include "sys/types.h"

struct group {
    char* gr_name;
    char* gr_passwd;
    gid_t gr_gid;
    char** gr_mem;
};

struct group* getgrgid(gid_t gid);
struct group* getgrnam(const char* name);
int getgrgid_r(gid_t gid, struct group* gr, char* buf, size_t size, struct group** result);
int getgrnam_r(const char* name, struct group* gr, char* buf, size_t size, struct group** result);

#endif //C_GRP_H
