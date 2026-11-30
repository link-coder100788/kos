ENTRY(_start)

/* BOOT_BASE is filled in by build.rs: 0x0 for QEMU's flash, 0x80000 on the
   Pi 5 (its firmware loads us there; config.txt's kernel_address). */
SECTIONS
{
    . = BOOT_BASE;

    .text.boot : { KEEP(*(.text.boot)) }

    /* One page for messages to the Pi's firmware, at a fixed place the
       kernel knows (mm::layout::MAILBOX_PAGE). The boot code must fit in
       the page before it. */
    . = BOOT_BASE + 0x1000;
    .mailbox : { KEEP(*(.mailbox)) }

    .text : { *(.text .text.*) }
    .rodata : { *(.rodata .rodata.*) }
    .data : { *(.data .data.*) }
    .bss : {
        __bss_start = .;
        *(.bss .bss.*)
        __bss_end = .;
    }
}
