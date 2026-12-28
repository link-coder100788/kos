// Where a dynamically linked program starts: the kernel loads the program
// and this linker (/.kos/lib/ld.so), and runs this with the registers a
// program's _start would get (sp at the stack's top, x30 the exit stub,
// tpidr_el0 the first thread's TLS block). dl_main loads the libraries,
// relocates everything and returns the program's entry point, which then
// starts with those same registers.

.text
.global _dl_start
.type _dl_start, %function
_dl_start:
    mov x19, x30
    mov x20, sp
    bl dl_main
    mov sp, x20
    mov x30, x19
    mov x16, x0
    mov x0, #0
    mov x19, #0
    mov x20, #0
    br x16

// A TLS descriptor's function for a variable in static TLS (every
// library's TLS is, here): the descriptor's second word is the variable's
// offset from the thread pointer, which is what the caller wants back in
// x0. It may only change x0 (AArch64's TLSDESC calling convention).
.global _dl_tlsdesc_static
.type _dl_tlsdesc_static, %function
_dl_tlsdesc_static:
    ldr x0, [x0, #8]
    ret

// Sets the calling thread's thread pointer.
.global _dl_set_tp
.type _dl_set_tp, %function
_dl_set_tp:
    msr tpidr_el0, x0
    ret

.global _dl_get_tp
.type _dl_get_tp, %function
_dl_get_tp:
    mrs x0, tpidr_el0
    ret
