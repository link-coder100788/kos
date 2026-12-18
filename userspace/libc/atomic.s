// Atomic operations and the thread pointer, for pthreads (pthread.c).
// Each is sequentially consistent: acquire on the load, release on the
// store. tcc's assembler can't write exclusive loads and stores, barriers
// or system registers, so every instruction is spelled as its encoding
// (from clang's assembler), with the instruction beside it (<fn+N> is a
// branch target, N bytes into the function). Branches are
// relative, so the encodings don't depend on where the code lands.

.text

// int __kos_cas32(volatile int* p, int expected, int desired): if *p is
// expected, makes it desired. Returns what *p was.
.global __kos_cas32
__kos_cas32:
    .int 0x885ffc03  // ldaxr w3, [x0]
    .int 0x6b01007f  // cmp w3, w1
    .int 0x540000a1  // b.ne <fn+0x1c>
    .int 0x8804fc02  // stlxr w4, w2, [x0]
    .int 0x35ffff84  // cbnz w4, <fn+0>
    .int 0x2a0303e0  // mov w0, w3
    .int 0xd65f03c0  // ret
    .int 0xd5033f5f  // clrex
    .int 0x2a0303e0  // mov w0, w3
    .int 0xd65f03c0  // ret

// long __kos_cas64(volatile long* p, long expected, long desired)
.global __kos_cas64
__kos_cas64:
    .int 0xc85ffc03  // ldaxr x3, [x0]
    .int 0xeb01007f  // cmp x3, x1
    .int 0x540000a1  // b.ne <fn+0x1c>
    .int 0xc804fc02  // stlxr w4, x2, [x0]
    .int 0x35ffff84  // cbnz w4, <fn+0>
    .int 0xaa0303e0  // mov x0, x3
    .int 0xd65f03c0  // ret
    .int 0xd5033f5f  // clrex
    .int 0xaa0303e0  // mov x0, x3
    .int 0xd65f03c0  // ret

// int __kos_swap32(volatile int* p, int v): *p = v; returns what it was.
.global __kos_swap32
__kos_swap32:
    .int 0x885ffc02  // ldaxr w2, [x0]
    .int 0x8803fc01  // stlxr w3, w1, [x0]
    .int 0x35ffffc3  // cbnz w3, <fn+0>
    .int 0x2a0203e0  // mov w0, w2
    .int 0xd65f03c0  // ret

// int __kos_add32(volatile int* p, int v): *p += v; returns what it was.
.global __kos_add32
__kos_add32:
    .int 0x885ffc02  // ldaxr w2, [x0]
    .int 0x0b010043  // add w3, w2, w1
    .int 0x8804fc03  // stlxr w4, w3, [x0]
    .int 0x35ffffa4  // cbnz w4, <fn+0>
    .int 0x2a0203e0  // mov w0, w2
    .int 0xd65f03c0  // ret

// long __kos_add64(volatile long* p, long v)
.global __kos_add64
__kos_add64:
    .int 0xc85ffc02  // ldaxr x2, [x0]
    .int 0x8b010043  // add x3, x2, x1
    .int 0xc804fc03  // stlxr w4, x3, [x0]
    .int 0x35ffffa4  // cbnz w4, <fn+0>
    .int 0xaa0203e0  // mov x0, x2
    .int 0xd65f03c0  // ret

// int __kos_load32(volatile int* p)
.global __kos_load32
__kos_load32:
    .int 0x88dffc00  // ldar w0, [x0]
    .int 0xd65f03c0  // ret

// void __kos_store32(volatile int* p, int v)
.global __kos_store32
__kos_store32:
    .int 0x889ffc01  // stlr w1, [x0]
    .int 0xd65f03c0  // ret

// void* __kos_load_ptr(void* volatile* p)
.global __kos_load_ptr
__kos_load_ptr:
    .int 0xc8dffc00  // ldar x0, [x0]
    .int 0xd65f03c0  // ret

// void __kos_store_ptr(void* volatile* p, void* v)
.global __kos_store_ptr
__kos_store_ptr:
    .int 0xc89ffc01  // stlr x1, [x0]
    .int 0xd65f03c0  // ret

// void __kos_fence(void): a full memory barrier.
.global __kos_fence
__kos_fence:
    .int 0xd5033bbf  // dmb ish
    .int 0xd65f03c0  // ret

// void* __kos_get_tp(void): the thread pointer (TPIDR_EL0).
.global __kos_get_tp
__kos_get_tp:
    .int 0xd53bd040  // mrs x0, TPIDR_EL0
    .int 0xd65f03c0  // ret

// void __kos_set_tp(void* tp)
.global __kos_set_tp
__kos_set_tp:
    .int 0xd51bd040  // msr TPIDR_EL0, x0
    .int 0xd65f03c0  // ret

// void __kos_unmap_and_exit(void* addr, size_t len): unmaps the calling
// thread's own stack and ends the thread, touching no memory in between
// (a detached thread freeing itself). Memory syscall 4, MUNMAP (9); then
// process syscall 13, THREAD_EXIT (22).
.global __kos_unmap_and_exit
__kos_unmap_and_exit:
    .int 0xd2800130  // mov x16, #0x9
    .int 0xd4000081  // svc #0x4
    .int 0xd28002d0  // mov x16, #0x16
    .int 0xd40001a1  // svc #0xd
    .int 0x14000000  // b <fn+0x10>
