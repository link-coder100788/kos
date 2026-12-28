#ifndef C_SYS_KOS_DL_H
#define C_SYS_KOS_DL_H

#include "../__kos_c.h"
__KOS_BEGIN_C

// How the C library reaches the dynamic linker (/.kos/lib/ld.so, see
// userspace/ld) for dlopen and the rest of dlfcn.h: once it has loaded a
// dynamically linked program, the linker points the library's __kos_dl at
// this table. In a static program __kos_dl stays NULL and dlopen fails.

__KOS_END_C
#include <stddef.h>
__KOS_BEGIN_C

struct kos_dl_info;

struct kos_dl_api {
    int version;  // KOS_DL_VERSION
    void* (*open)(const char* path, int flags);
    // caller: the address dlsym was called from, for RTLD_NEXT.
    void* (*sym)(void* handle, const char* name, const void* caller);
    int (*close)(void* handle);
    // The last error, or NULL (it's cleared).
    char* (*error)(void);
    // dladdr: fills fname, fbase, sname, saddr (Dl_info's layout).
    int (*addr)(const void* addr, void* info);
    // Calls fn for each loaded object (dl_iterate_phdr).
    int (*iterate)(int (*fn)(void* info, size_t size, void* data), void* data);
    // Version 2: a handle's struct link_map (link.h), for dlinfo.
    void* (*linkmap)(void* handle);
};

#define KOS_DL_VERSION 2

extern const struct kos_dl_api* __kos_dl;

__KOS_END_C
#endif // C_SYS_KOS_DL_H
