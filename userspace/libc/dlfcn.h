#ifndef C_DLFCN_H
#define C_DLFCN_H

#include "__kos_c.h"
__KOS_BEGIN_C

// Dynamic loading (posix.c), done by the dynamic linker, /.kos/lib/ld.so.
// Libraries are ELF shared objects named lib<name>.dylib, found by name in
// LD_LIBRARY_PATH, then /.kos/lib and /lib, or by a path with a '/'.
// Symbols are bound when the library is loaded (RTLD_LAZY is RTLD_NOW).
// Libraries loaded by dlopen share 8 KiB for their thread-local variables;
// threads that already existed (other than the one calling dlopen) see
// them start at zero.
//
// In a statically linked program (tcc's, and programs linked with libc.a)
// there's no linker: dlopen fails (dlerror says why), except dlopen(NULL),
// whose handle finds nothing with dlsym.

#define RTLD_LAZY 0x1
#define RTLD_NOW 0x2
#define RTLD_NOLOAD 0x4
#define RTLD_GLOBAL 0x100
#define RTLD_NODELETE 0x1000
#define RTLD_LOCAL 0
#define RTLD_DEFAULT ((void*)0)
#define RTLD_NEXT ((void*)-1)

typedef struct {
    const char* dli_fname;
    void* dli_fbase;
    const char* dli_sname;
    void* dli_saddr;
} Dl_info;

void* dlopen(const char* path, int flags) __KOS_NOTHROW;
void* dlsym(void* handle, const char* name) __KOS_NOTHROW;
int dlclose(void* handle) __KOS_NOTHROW;
char* dlerror(void) __KOS_NOTHROW;
int dladdr(const void* addr, Dl_info* info) __KOS_NOTHROW;

// dlinfo's requests: RTLD_DI_LINKMAP puts the handle's struct link_map*
// (link.h) in *(struct link_map**)arg. 0, or -1 (dlerror says why).
#define RTLD_DI_LINKMAP 2
int dlinfo(void* handle, int request, void* arg) __KOS_NOTHROW;

__KOS_END_C
#endif //C_DLFCN_H
