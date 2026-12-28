#ifndef C_DIRENT_H
#define C_DIRENT_H

#include "__kos_c.h"
__KOS_BEGIN_C

// Reading folders: opendir(), then readdir() until it returns NULL. The
// listing is taken when the folder is opened, and doesn't include "." or
// "..".

__KOS_END_C
#include "sys/types.h"
__KOS_BEGIN_C

#define DT_UNKNOWN 0
#define DT_DIR 4
#define DT_REG 8

struct dirent {
    ino_t d_ino;
    unsigned char d_type;
    char d_name[256];
};

typedef struct DIR DIR;

// d_ino is the entry's place in the listing (1, 2, ...), not a real
// inode number; d_type is DT_DIR or DT_REG.

// Opens a folder for reading. NULL with errno (ENOENT, ENOTDIR, EACCES,
// ENOMEM) if it can't.
DIR* opendir(const char* path) __KOS_NOTHROW;
// The next entry (overwritten by the next call), or NULL after the last.
// The order is the folder's own, not sorted.
struct dirent* readdir(DIR* dir);
// Back to the first entry (of the same listing: not read again).
void rewinddir(DIR* dir) __KOS_NOTHROW;
// Frees dir. Returns 0.
int closedir(DIR* dir) __KOS_NOTHROW;
// A listing isn't kept open as a descriptor on KOS: -1 with ENOTSUP.
int dirfd(DIR* dir) __KOS_NOTHROW;

__KOS_END_C
#endif //C_DIRENT_H
