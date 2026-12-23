#include "../libc/sys.h"
#include "../libc/stdio.h"

void _start(void) {
    int id = getuid();
    printf("id: you are user id %u", id);
    exit(0);
}
