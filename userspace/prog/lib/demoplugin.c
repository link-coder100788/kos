// A plugin dl_demo loads with dlopen (/programs/lib/libdemoplugin.dylib):
// it uses the C library the program already has, and calls back into the
// program (host_value, which dl_demo exports with --export-dynamic).
#include <stdio.h>
#include <stdlib.h>

int host_value(void);

static int constructed;
// A thread-local variable in a library loaded by dlopen.
__thread int plugin_tls = 5;

int plugin_tls_bump(void) {
    return ++plugin_tls;
}

__attribute__((constructor)) static void construct(void) {
    constructed = 1;
}

int plugin_constructed(void) {
    return constructed;
}

int plugin_add(int a, int b) {
    return a + b;
}

char* plugin_greet(const char* who) {
    char* s = malloc(64);
    if (s) snprintf(s, 64, "hello, %s", who);
    return s;
}

int plugin_twice_host_value(void) {
    return 2 * host_value();
}
