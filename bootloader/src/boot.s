// Every core starts here: core 0 at power-on, the others when the kernel
// starts them with PSCI CPU_ON (mm::layout::BOOT_ENTRY), and a secondary
// core again when it restarts itself.
//
// QEMU starts cores at EL1. The Pi 5's firmware (TF-A) starts them at
// EL2, the hypervisor's level, so they drop to EL1 first: the kernel only
// uses EL1 registers.

.section .text.boot, "ax"
.global _start

_start:
    mrs x9, CurrentEL
    lsr x9, x9, #2
    cmp x9, #2
    b.ne at_el1
    // EL1 is AArch64; its view of MIDR/MPIDR is the real one; it may use
    // the physical timer and counter, and the FP/SIMD registers; and it
    // starts with its MMU off.
    mov x9, #(1 << 31)
    msr hcr_el2, x9
    mrs x9, midr_el1
    msr vpidr_el2, x9
    mrs x9, mpidr_el1
    msr vmpidr_el2, x9
    mrs x9, cnthctl_el2
    orr x9, x9, #3
    msr cnthctl_el2, x9
    msr cntvoff_el2, xzr
    mov x9, #0x33ff
    msr cptr_el2, x9
    msr hstr_el2, xzr
    ldr x9, =0x30d00800
    msr sctlr_el1, x9
    mov x9, #0x3c5              // EL1h, interrupts masked
    msr spsr_el2, x9
    adr x9, at_el1
    msr elr_el2, x9
    eret

at_el1:
    // Core number: QEMU numbers cores in MPIDR affinity level 0, the Pi 5
    // in level 1; the other is 0 either way.
    mrs x0, mpidr_el1
    and x1, x0, #0xFF
    ubfx x0, x0, #8, #8
    orr x0, x0, x1
    cbz x0, primary_core

secondary_cores:
    sub x2, x0, #1           // Shift ID to (0, 1, 2, or 3) for clean indexing
    mov x3, #0x10000         // Each core gets a 64 KB stack (0x10000 bytes)
    mul x3, x2, x3           // x3 = (Core ID - 1) * 64 KB
    ldr x4, =0x40080000      // Stack Base limit (Core 0 stack sits safe above this)
    sub sp, x4, x3           // Assign isolated stack pointer
    mov x1, #(3 << 20)
    msr cpacr_el1, x1
    isb
    cmp x0, #2
    b.ls run_secondary       // If Core ID <= 2 (Cores 1 & 2), jump to secondary loop

run_tertiary:
    ldr x1, =0x40202000      // Async core entry address (__tertiary_entry_start)
    br x1

run_secondary:
    ldr x1, =0x40201000      // Sync core entry address (__secondary_entry_start)
    br x1

primary_core:
    ldr x1, =0x40100000
    mov sp, x1
    mov x0, #(3 << 20)
    msr cpacr_el1, x0
    isb
    bl bootloader_main

2:
    wfe
    b 2b
.ltorg
