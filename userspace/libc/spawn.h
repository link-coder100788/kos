#ifndef C_SPAWN_H
#define C_SPAWN_H

#include "__kos_c.h"
__KOS_BEGIN_C

// Starting another program (process.c) without copying this one (fork +
// exec does that): it starts beside this one, which carries on, and its id
// is what waitpid (sys/wait.h) waits for.
//
// The new program gets only descriptors 0, 1 and 2, so file actions only
// matter for those: dup2 and open onto 0-2 work; closing one of them
// leaves it as it was (it always gets something), and actions on higher
// descriptors are done (open) or ignored (dup2, close). Its current
// folder and user are this program's. No attribute flags do anything yet.

__KOS_END_C
#include "sys/types.h"
__KOS_BEGIN_C

struct kos_file_action {
    char kind;  // 'd' dup2, 'c' close, 'o' open
    int fd, from, flags;
    mode_t mode;
    char* path;
};

typedef struct {
    struct kos_file_action* actions;
    int n, cap;
} posix_spawn_file_actions_t;

typedef struct {
    short flags;
} posix_spawnattr_t;

#define POSIX_SPAWN_RESETIDS 0x01
#define POSIX_SPAWN_SETPGROUP 0x02
#define POSIX_SPAWN_SETSIGDEF 0x04
#define POSIX_SPAWN_SETSIGMASK 0x08

// Starts the program at path (with or without its .elf, .elf.b64 or .kbin
// extension) with argv (argv[0] is the name it sees) and envp ("NAME=value"
// strings; both end in NULL), and puts its id in *pid (if pid isn't NULL).
// Returns 0, or an error number (not -1 and errno): ENOENT, EACCES,
// ENOEXEC (not a program), EAGAIN (too many running), ENOMEM.
int posix_spawn(pid_t* pid, const char* path, const posix_spawn_file_actions_t* actions,
                const posix_spawnattr_t* attr, char* const argv[], char* const envp[]) __KOS_NOTHROW;
// posix_spawn, but a file name without a '/' is looked for in PATH's
// folders (/bin if it isn't set).
int posix_spawnp(pid_t* pid, const char* file, const posix_spawn_file_actions_t* actions,
                 const posix_spawnattr_t* attr, char* const argv[], char* const envp[]) __KOS_NOTHROW;

// A list of file actions: init it, add to it, pass it, then destroy it.
// Each returns 0, or an error number.
int posix_spawn_file_actions_init(posix_spawn_file_actions_t* actions) __KOS_NOTHROW;
int posix_spawn_file_actions_destroy(posix_spawn_file_actions_t* actions) __KOS_NOTHROW;
// Its descriptor `to` is our fd.
int posix_spawn_file_actions_adddup2(posix_spawn_file_actions_t* actions, int fd, int to) __KOS_NOTHROW;
// Its descriptor fd is path, opened with open(path, flags, mode).
int posix_spawn_file_actions_addopen(posix_spawn_file_actions_t* actions, int fd, const char* path, int flags, mode_t mode) __KOS_NOTHROW;
int posix_spawn_file_actions_addclose(posix_spawn_file_actions_t* actions, int fd) __KOS_NOTHROW;

int posix_spawnattr_init(posix_spawnattr_t* attr) __KOS_NOTHROW;
int posix_spawnattr_destroy(posix_spawnattr_t* attr) __KOS_NOTHROW;
int posix_spawnattr_setflags(posix_spawnattr_t* attr, short flags) __KOS_NOTHROW;
int posix_spawnattr_getflags(const posix_spawnattr_t* attr, short* flags) __KOS_NOTHROW;

__KOS_END_C
#endif //C_SPAWN_H
