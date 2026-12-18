// What V's generated C calls that KOS's libc doesn't have (see
// include/kos_v.h). Linked into every V program.
#include "kos_v.h"
#include "pthread.h"

unsigned v3_gettid(void) {
    return (unsigned)gettid();
}
