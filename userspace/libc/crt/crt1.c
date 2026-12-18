// The start of a program that has a main(): turns the command line into
// argc and argv, calls main, and exits with what it returns. /bin/tcc
// links it into every program it builds (unless -nostartfiles), and clang
// builds it into every program with the rest of the library.
//
// _start is weak, so a program with its own _start (everything in
// userspace/prog and userspace/cmd) gets that one instead, and main is a
// weak reference, so such a program needn't have a main at all.
//
// argv comes from the kernel's argv block (args sub-command 1): argv[0]
// is the name the program was started by.

#include "../sys.h"
#include "../syscall.h"
#include "../string.h"

// Fills environ (stdlib.c).
void __kos_env_init(void);

__attribute__((weak)) int main(int argc, char** argv);

// Turns the argv block (NUL-ended strings) into argc and argv.
static int read_argv(char*** out) {
    static char* none[] = {"program", 0};
    *out = none;
    long len = (long)KOS_SVC(0xa, 1, 0, 0, 0, 0, 0);
    if (len <= 0) return 1;
    char* block = alloc(len + 1);
    if (!block) return 1;
    KOS_SVC(0xa, 1, block, len, 0, 0, 0);
    block[len] = 0;
    int argc = 0;
    for (long i = 0; i < len; i++)
        if (!block[i]) argc++;
    char** argv = alloc((argc + 1) * sizeof *argv);
    if (!argv) return 1;
    char* p = block;
    for (int i = 0; i < argc; i++, p += strlen(p) + 1) argv[i] = p;
    argv[argc] = 0;
    *out = argv;
    return argc;
}

__attribute__((weak)) void _start(void) {
    char** argv;
    int argc = read_argv(&argv);
    __kos_env_init();
    exit(main(argc, argv));
}
