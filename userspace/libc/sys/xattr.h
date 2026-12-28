#ifndef C_SYS_XATTR_H
#define C_SYS_XATTR_H

#include "../__kos_c.h"
__KOS_BEGIN_C

// Extended attributes (linux.c). KOS's files have none: ENOTSUP.

__KOS_END_C
#include "types.h"
__KOS_BEGIN_C

#define XATTR_CREATE 1
#define XATTR_REPLACE 2

ssize_t getxattr(const char* path, const char* name, void* value, size_t size) __KOS_NOTHROW;
ssize_t fgetxattr(int fd, const char* name, void* value, size_t size) __KOS_NOTHROW;
int setxattr(const char* path, const char* name, const void* value, size_t size, int flags) __KOS_NOTHROW;
int fsetxattr(int fd, const char* name, const void* value, size_t size, int flags) __KOS_NOTHROW;
int fremovexattr(int fd, const char* name) __KOS_NOTHROW;
ssize_t flistxattr(int fd, char* list, size_t size) __KOS_NOTHROW;

__KOS_END_C
#endif // C_SYS_XATTR_H
