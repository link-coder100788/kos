#ifndef C_DLFCN_H
#define C_DLFCN_H

// Dynamic loading (posix.c). KOS programs are static, so there's nothing
// to load: dlopen always fails (dlerror says why), except dlopen(NULL),
// whose handle finds nothing with dlsym. Link what you need in.

#define RTLD_LAZY 0x1
#define RTLD_NOW 0x2
#define RTLD_GLOBAL 0x100
#define RTLD_LOCAL 0
#define RTLD_DEFAULT ((void*)0)
#define RTLD_NEXT ((void*)-1)

typedef struct {
    const char* dli_fname;
    void* dli_fbase;
    const char* dli_sname;
    void* dli_saddr;
} Dl_info;

void* dlopen(const char* path, int flags);
void* dlsym(void* handle, const char* name);
int dlclose(void* handle);
char* dlerror(void);
int dladdr(const void* addr, Dl_info* info);

#endif //C_DLFCN_H
