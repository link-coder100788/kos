// Dynamic linking on KOS: dl_demo is linked with libc.dylib and
// libdemotls.dylib (thread-local variables in a library), and loads
// libdemoplugin.dylib with dlopen. Prints "dl ok" if everything worked,
// else what didn't.
#include <dlfcn.h>
#include <link.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int demotls_bump(void);
void demotls_set_label(const char* label);
const char* demotls_label_of_this_thread(void);
extern int demotls_loads;

static int failures;

#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL: " __VA_ARGS__); printf("\n"); failures++; } } while (0)

// For the plugin to call (dl_demo is linked with --export-dynamic).
int host_value(void) {
    return 21;
}

static void* thread_main(void* arg) {
    demotls_set_label((const char*)arg);
    int a = demotls_bump();
    int b = demotls_bump();
    int ok = a == 6 && b == 7 && !strcmp(demotls_label_of_this_thread(), (const char*)arg);
    return (void*)(long)ok;
}

static void* bump_in_thread(void* fn) {
    return (void*)(long)((int (*)(void))fn)();
}

static int count_objects(struct dl_phdr_info* info, size_t size, void* data) {
    (void)size;
    if (strstr(info->dlpi_name, "libc.dylib")) ((int*)data)[0]++;
    ((int*)data)[1]++;
    return 0;
}

int main(void) {
    // The library linked in: TLS per thread, constructors ran once.
    CHECK(demotls_loads == 1, "libdemotls's constructor ran %d times", demotls_loads);
    CHECK(demotls_bump() == 6, "first thread's counter");
    pthread_t t[3];
    const char* labels[3] = {"one", "two", "three"};
    for (int i = 0; i < 3; i++) CHECK(!pthread_create(&t[i], NULL, thread_main, (void*)labels[i]), "pthread_create");
    for (int i = 0; i < 3; i++) {
        void* ok;
        pthread_join(t[i], &ok);
        CHECK(ok, "thread %d's TLS", i);
    }
    CHECK(demotls_bump() == 7, "first thread's counter after the threads");
    CHECK(!strcmp(demotls_label_of_this_thread(), "main"), "first thread's label is %s", demotls_label_of_this_thread());

    // dlopen and friends.
    CHECK(!dlopen("libnothere.dylib", RTLD_NOW), "dlopen of a missing library");
    const char* e = dlerror();
    CHECK(e && strstr(e, "libnothere.dylib"), "dlerror after a failed dlopen: %s", e ? e : "(null)");
    CHECK(!dlerror(), "dlerror is cleared");

    char path[256];
    Dl_info me;
    CHECK(dladdr((void*)main, &me) && me.dli_sname && !strcmp(me.dli_sname, "main"), "dladdr(main)");
    // The plugin is in lib/, next to this program.
    snprintf(path, sizeof path, "%s", me.dli_fname ? me.dli_fname : "/programs/dl_demo.elf.b64");
    char* slash = strrchr(path, '/');
    if (slash) strcpy(slash + 1, "lib/libdemoplugin.dylib");
    void* h = dlopen(path, RTLD_NOW);
    CHECK(h, "dlopen %s: %s", path, dlerror());
    if (h) {
        int (*constructed)(void) = (int (*)(void))dlsym(h, "plugin_constructed");
        int (*add)(int, int) = (int (*)(int, int))dlsym(h, "plugin_add");
        char* (*greet)(const char*) = (char* (*)(const char*))dlsym(h, "plugin_greet");
        int (*twice)(void) = (int (*)(void))dlsym(h, "plugin_twice_host_value");
        CHECK(constructed && constructed(), "the plugin's constructor");
        CHECK(add && add(2, 40) == 42, "plugin_add");
        char* g = greet ? greet("KOS") : NULL;
        CHECK(g && !strcmp(g, "hello, KOS"), "plugin_greet: %s", g ? g : "(null)");
        free(g);
        CHECK(twice && twice() == 42, "the plugin calling back into the program");
        // Its thread-local variable: 5 to start with, in this thread and
        // in a thread made after the dlopen.
        int (*bump)(void) = (int (*)(void))dlsym(h, "plugin_tls_bump");
        CHECK(bump && bump() == 6 && bump() == 7, "the plugin's TLS in this thread");
        pthread_t pt;
        void* r = NULL;
        pthread_create(&pt, NULL, (void* (*)(void*))(void*)bump_in_thread, (void*)bump);
        pthread_join(pt, &r);
        CHECK((long)r == 6, "the plugin's TLS in a new thread: %ld", (long)r);
        CHECK(bump && bump() == 8, "this thread's copy is its own");
        CHECK(!dlsym(h, "no_such_symbol"), "dlsym of a missing symbol");
        CHECK(dlerror() != NULL, "dlerror after a failed dlsym");
        Dl_info info;
        CHECK(add && dladdr((void*)add, &info) && info.dli_sname && !strcmp(info.dli_sname, "plugin_add") && strstr(info.dli_fname, "libdemoplugin"), "dladdr(plugin_add)");
        // A RTLD_LOCAL library's symbols aren't global.
        CHECK(!dlsym(RTLD_DEFAULT, "plugin_add"), "a local library's symbol is global");
        CHECK(!dlclose(h), "dlclose");
    }
    // The global scope has the C library.
    CHECK(dlsym(RTLD_DEFAULT, "printf") == (void*)printf, "dlsym(RTLD_DEFAULT, printf)");
    CHECK(dlsym(dlopen(NULL, 0), "host_value") == (void*)host_value, "dlsym(dlopen(NULL), host_value)");
    int counts[2] = {0, 0};
    dl_iterate_phdr(count_objects, counts);
    CHECK(counts[0] == 1 && counts[1] >= 3, "dl_iterate_phdr: %d libc, %d objects", counts[0], counts[1]);

    if (failures) {
        printf("dl: %d failed\n", failures);
        return 1;
    }
    printf("dl ok\n");
    return 0;
}
