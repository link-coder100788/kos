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
//
// A statically linked program's constructors (.init_array: C++ globals,
// __attribute__((constructor))) run here, before main. In a dynamically
// linked one ld.so runs them, so _start leaves them alone when the
// program has an interpreter (PT_INTERP).

#include "../sys.h"
#include "../syscall.h"
#include "../string.h"

// Fills environ (stdlib.c).
void __kos_env_init(void);
extern char** environ;

__attribute__((weak)) int main(int argc, char** argv);

// From the linker (lld); weak, so a linker without them (tcc's) leaves
// them 0 and nothing runs.
struct elf_ehdr {
    unsigned char ident[16];
    unsigned short type, machine;
    unsigned int version;
    unsigned long entry, phoff, shoff;
    unsigned int flags;
    unsigned short ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
};
struct elf_phdr {
    unsigned int type, flags;
    unsigned long offset, vaddr, paddr, filesz, memsz, align;
};
#define PT_INTERP 3
extern const struct elf_ehdr __ehdr_start __attribute__((weak, visibility("hidden")));
extern void (*__init_array_start[])(void) __attribute__((weak, visibility("hidden")));
extern void (*__init_array_end[])(void) __attribute__((weak, visibility("hidden")));

static void run_static_init(int argc, char** argv) {
    const struct elf_ehdr* eh = &__ehdr_start;
    if (!eh || !__init_array_start) return;
    const struct elf_phdr* ph = (const struct elf_phdr*)((const char*)eh + eh->phoff);
    for (int i = 0; i < eh->phnum; i++)
        if (ph[i].type == PT_INTERP) return;
    for (void (**f)(void) = __init_array_start; f < __init_array_end; f++) {
        // glibc passes (argc, argv, envp); constructors may take them.
        void (*fn)(int, char**, char**) = (void (*)(int, char**, char**))*f;
        if (fn && (unsigned long)fn != (unsigned long)-1) fn(argc, argv, environ);
    }
}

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
    run_static_init(argc, argv);
    exit(main(argc, argv));
}
