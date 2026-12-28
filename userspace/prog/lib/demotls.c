// A library dl_demo is linked with (/programs/lib/libdemotls.dylib, found
// through dl_demo's DT_RUNPATH, $ORIGIN/lib): thread-local variables in a
// library, which every thread gets its own copies of.
#include <string.h>

__thread int demotls_counter = 5;
__thread char demotls_label[16] = "main";
// Plain data the program reads through the GOT.
int demotls_loads = 0;

__attribute__((constructor)) static void loaded(void) {
    demotls_loads++;
}

int demotls_bump(void) {
    return ++demotls_counter;
}

void demotls_set_label(const char* label) {
    strncpy(demotls_label, label, sizeof demotls_label - 1);
}

const char* demotls_label_of_this_thread(void) {
    return demotls_label;
}
