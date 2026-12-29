// What a JVM needs from the kernel, tried: faults as signals (SIGSEGV,
// SIGILL, SIGTRAP) with the fault's address and the registers, which the
// handler can change to carry on elsewhere; mprotect that really
// protects (guard pages, write protection, execute permission); code a
// program writes and then runs, and rewrites in a read-write-execute page;
// mmap honoring an address hint; an alternate signal stack for a thread
// whose stack overflowed; EFAULT instead of a crash for bad buffers.
// Prints "faults ok" if everything worked, else what didn't.
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <ucontext.h>
#include <unistd.h>

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL: " __VA_ARGS__); printf("\n"); failures++; } } while (0)

#define PAGE 4096

// What the last handler saw.
static volatile int got_sig, got_code;
static volatile uintptr_t got_addr, got_fault;
// What the SIGSEGV handler does: skip the instruction, or make the page
// readable and writable and run it again.
enum { SKIP, UNPROTECT };
static volatile int segv_mode;

static void handler(int sig, siginfo_t* info, void* ctx) {
    ucontext_t* uc = ctx;
    got_sig = sig;
    got_code = info->si_code;
    got_addr = (uintptr_t)info->si_addr;
    got_fault = uc->uc_mcontext.fault_address;
    if (sig == SIGSEGV && segv_mode == UNPROTECT) {
        mprotect((void*)(got_addr & ~(uintptr_t)(PAGE - 1)), PAGE, PROT_READ | PROT_WRITE);
        return;  // runs the instruction again
    }
    if (sig == SIGSEGV && got_addr == uc->uc_mcontext.pc) {
        // Fetching the instruction itself faulted: return -1 to the caller.
        uc->uc_mcontext.regs[0] = (uint64_t)-1;
        uc->uc_mcontext.pc = uc->uc_mcontext.regs[30];
        return;
    }
    // Carry on after the faulting instruction (AArch64's are all 4 bytes).
    uc->uc_mcontext.pc += 4;
}

static void handle(int sig, int flags) {
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = handler;
    sa.sa_flags = SA_SIGINFO | flags;
    sigaction(sig, &sa, NULL);
}

// A load the compiler can't drop or move: exactly one instruction.
static uint64_t load(volatile uint64_t* p) {
    uint64_t v;
    __asm__ volatile("ldr %0, [%1]" : "=r"(v) : "r"(p) : "memory");
    return v;
}

static void store(volatile uint64_t* p, uint64_t v) {
    __asm__ volatile("str %0, [%1]" ::"r"(v), "r"(p) : "memory");
}

static void reset(void) {
    got_sig = got_code = 0;
    got_addr = got_fault = 0;
}

// ---- a thread overflowing its stack ---------------------------------------------

static volatile int overflowed;
static volatile int depth;

static void after_overflow(void) {
    overflowed = 1;
    pthread_exit(NULL);
}

static void overflow_handler(int sig, siginfo_t* info, void* ctx) {
    (void)sig, (void)info;
    ucontext_t* uc = ctx;
    // Running on the alternate stack: the thread's own is full. Carry on
    // in after_overflow, on what's left of the alternate stack.
    uc->uc_mcontext.pc = (uintptr_t)after_overflow;
    uc->uc_mcontext.sp = ((uintptr_t)&uc - 512) & ~(uintptr_t)15;
}

static int recurse(int n) {
    volatile char pad[256];
    pad[0] = (char)n;
    depth = n;
    if (depth < 0) return 0;  // never: it recurses until the stack runs out
    return recurse(n + 1) + pad[0];
}

static void* overflowing_thread(void* arg) {
    (void)arg;
    stack_t ss;
    ss.ss_sp = malloc(SIGSTKSZ);
    ss.ss_size = SIGSTKSZ;
    ss.ss_flags = 0;
    if (sigaltstack(&ss, NULL) != 0) return (void*)1;
    stack_t now;
    sigaltstack(NULL, &now);
    if (now.ss_sp != ss.ss_sp || now.ss_flags != 0) return (void*)2;
    recurse(0);
    return (void*)3;
}

int main(void) {
    handle(SIGSEGV, 0);
    handle(SIGILL, 0);
    handle(SIGTRAP, 0);

    // A null pointer: SIGSEGV, SEGV_MAPERR, the address in si_addr.
    reset();
    segv_mode = SKIP;
    load((volatile uint64_t*)8);
    CHECK(got_sig == SIGSEGV && got_code == SEGV_MAPERR && got_addr == 8 && got_fault == 8,
          "null load: sig %d code %d addr %lx", got_sig, got_code, (unsigned long)got_addr);
    // Twice: the handler's signal is unblocked again afterwards.
    reset();
    store((volatile uint64_t*)16, 1);
    CHECK(got_sig == SIGSEGV && got_addr == 16, "second fault");

    // A guard page: PROT_NONE, touched, made accessible by the handler,
    // and the load run again.
    volatile uint64_t* p = mmap(NULL, 2 * PAGE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(p != MAP_FAILED, "mmap");
    p[0] = 41;
    CHECK(mprotect((void*)p, PAGE, PROT_NONE) == 0, "mprotect PROT_NONE");
    reset();
    segv_mode = UNPROTECT;
    uint64_t v = load(p);
    CHECK(got_sig == SIGSEGV && got_code == SEGV_ACCERR && got_addr == (uintptr_t)p && v == 41,
          "guard page: sig %d code %d value %lu", got_sig, got_code, (unsigned long)v);
    // An untouched page of a PROT_NONE region is SEGV_ACCERR too.
    reset();
    mprotect((void*)(p + PAGE / 8), PAGE, PROT_NONE);
    v = load(p + PAGE / 8);
    CHECK(got_sig == SIGSEGV && got_code == SEGV_ACCERR && v == 0, "untouched PROT_NONE page");

    // Write protection on a page in use: reads work, a write faults.
    p[0] = 7;
    mprotect((void*)p, PAGE, PROT_READ);
    reset();
    segv_mode = SKIP;
    CHECK(load(p) == 7 && got_sig == 0, "reading a read-only page");
    store(p, 8);
    CHECK(got_sig == SIGSEGV && got_code == SEGV_ACCERR && p[0] == 7, "writing a read-only page");
    // A syscall writing into it fails instead.
    int fds[2];
    pipe(fds);
    write(fds[1], "x", 1);
    errno = 0;
    CHECK(read(fds[0], (void*)p, 1) == -1 && errno == EFAULT, "read() into a read-only page: errno %d", errno);
    // ...and one reading from it works.
    CHECK(write(fds[1], (void*)p, 1) == 1, "write() from a read-only page");
    close(fds[0]);
    close(fds[1]);
    mprotect((void*)p, 2 * PAGE, PROT_READ | PROT_WRITE);
    p[0] = 9;
    CHECK(p[0] == 9, "writable again");

    // Code written at run time: made executable, then run.
    uint32_t* code = mmap(NULL, PAGE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    code[0] = 0x52800540;  // mov w0, #42
    code[1] = 0xd65f03c0;  // ret
    code[2] = 0x00000000;  // udf #0
    code[3] = 0xd4200000;  // brk #0
    code[4] = 0xd65f03c0;  // ret
    mprotect(code, PAGE, PROT_READ | PROT_EXEC);
    __builtin___clear_cache((char*)code, (char*)code + 20);
    int (*fn)(void) = (int (*)(void))(void*)code;
    CHECK(fn() == 42, "running generated code");
    // An undefined instruction and brk: SIGILL and SIGTRAP at the pc.
    reset();
    ((void (*)(void))(void*)(code + 2))();
    CHECK(got_sig == SIGTRAP && got_code == TRAP_BRKPT && got_addr == (uintptr_t)(code + 3), "SIGILL then SIGTRAP (last: %d)", got_sig);
    // Not executable any more: calling it faults on the instruction fetch
    // (the handler then returns to the caller with -1).
    mprotect(code, PAGE, PROT_READ | PROT_WRITE);
    reset();
    segv_mode = SKIP;
    CHECK(fn() == -1 && got_sig == SIGSEGV && got_code == SEGV_ACCERR && got_addr == (uintptr_t)code,
          "running a page without PROT_EXEC: sig %d code %d", got_sig, got_code);

    // mmap's address hint is honored when nothing is there, as on Linux:
    // a JIT asks for addresses its code can encode cheaply. (This one is
    // in KOS's mmap area.)
    void* want = (void*)0x3800000000UL;
    void* got = mmap(want, PAGE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(got == want, "mmap hint: asked for %p, got %p", want, got);
    void* again = mmap(want, PAGE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(again != MAP_FAILED && again != want, "mmap hint that's taken: got %p", again);
    munmap(got, PAGE);
    munmap(again, PAGE);

    // A page that's writable and executable at once: code rewritten in
    // place and run again, with only the cache maintenance in between.
    uint32_t* rwx = mmap(NULL, PAGE, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    rwx[0] = 0x528000e0;  // mov w0, #7
    rwx[1] = 0xd65f03c0;  // ret
    __builtin___clear_cache((char*)rwx, (char*)rwx + 8);
    int (*gen)(void) = (int (*)(void))(void*)rwx;
    int first = gen();
    rwx[0] = 0x52800120;  // mov w0, #9
    __builtin___clear_cache((char*)rwx, (char*)rwx + 8);
    CHECK(first == 7 && gen() == 9, "rewriting code in a read-write-execute page");
    munmap(rwx, PAGE);

    // A thread overflowing its stack: its guard page faults, and the
    // handler runs on its alternate stack.
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = overflow_handler;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigaction(SIGSEGV, &sa, NULL);
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 64 * 1024);
    pthread_t t;
    void* result = NULL;
    pthread_create(&t, &attr, overflowing_thread, NULL);
    pthread_join(t, &result);
    CHECK(overflowed && result == NULL && depth > 50, "stack overflow on the alternate stack (result %ld, depth %d)", (long)result, depth);

    // Without a handler, a fault ends the program: 139.
    pid_t child = fork();
    if (child == 0) {
        signal(SIGSEGV, SIG_DFL);
        load((volatile uint64_t*)8);
        _exit(0);
    }
    int status = 0;
    waitpid(child, &status, 0);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 139, "unhandled fault: status %d", status);

    if (failures) {
        printf("faults: %d failed\n", failures);
        return 1;
    }
    printf("faults ok\n");
    return 0;
}
