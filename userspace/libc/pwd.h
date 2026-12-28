#ifndef C_PWD_H
#define C_PWD_H

#include "__kos_c.h"
__KOS_BEGIN_C

// User accounts (posix.c), from KOS's own: root is uid 0, everyone else
// 1000 and up. Home is /home/<name> (/ for root), the shell /bin/ksh, and
// there are no passwords to read here (pw_passwd is "x").

__KOS_END_C
#include "sys/types.h"
__KOS_BEGIN_C

struct passwd {
    char* pw_name;
    char* pw_passwd;
    uid_t pw_uid;
    gid_t pw_gid;     // the same as pw_uid: KOS has no groups
    char* pw_gecos;
    char* pw_dir;
    char* pw_shell;
};

// The account, in a struct the next call reuses; NULL if there's none.
struct passwd* getpwuid(uid_t uid);
struct passwd* getpwnam(const char* name);
// The same into *pw, with its strings in buf: 0 (with *result NULL if
// there's no such account), or ERANGE if buf is too small.
int getpwuid_r(uid_t uid, struct passwd* pw, char* buf, size_t size, struct passwd** result) __KOS_NOTHROW;
int getpwnam_r(const char* name, struct passwd* pw, char* buf, size_t size, struct passwd** result) __KOS_NOTHROW;
// KOS can't list accounts: getpwent gives only the caller's, once.
struct passwd* getpwent(void);
void setpwent(void) __KOS_NOTHROW;
void endpwent(void) __KOS_NOTHROW;

__KOS_END_C
#endif //C_PWD_H
