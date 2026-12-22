//! Memory layout.
//!
//! Physical memory (QEMU `virt` with `-m 512M`; see below for the Pi 5):
//!
//! ```text
//! 0x0000_0000 .. 0x0800_0000   flash (the bootloader runs from here)
//! 0x0800_0000 .. 0x4000_0000   MMIO: GIC, UART, fw_cfg, virtio, ...
//! 0x4000_0000 .. 0x4020_0000   DTB + boot stacks for every core
//! 0x4020_0000 .. _end          kernel image
//! _end        .. RAM_END       shared by the kernel heap and page frames:
//!                              the heap starts at _end (INITIAL_HEAP) and
//!                              grows up; mm::frame hands out frames for
//!                              page tables and programs from the top down
//! ```
//!
//! On a Raspberry Pi 5 (the `pi5` feature) RAM starts at 0, but the
//! firmware, TF-A, the device tree and the VideoCore's memory all live in
//! the first GiB, so KOS leaves it alone and uses 1-2 GiB, laid out as
//! above (`RAM_END` 0x8000_0000). Its devices are far above RAM, at
//! 0x10_xxxx_xxxx (the SoC's own) and 0x1c_xxxx_xxxx (RP1, through PCIe, where
//! the firmware leaves it with pciex4_reset=0; Linux moves it to 0x1f).
//! The bootloader is loaded at 0x80000 by the firmware rather than run
//! from flash, and keeps a page for talking to the firmware (`MAILBOX_PAGE`).
//!
//! So neither has a fixed share: the heap can use all the memory programs
//! aren't, and the other way round. (The heap never shrinks, though.)
//!
//! Virtual memory:
//!
//! ```text
//! 0x0000_0000_0000_0000..      TTBR0: the running program's own address
//!                              space (see `process`), or just the boot
//!                              stubs for kernel tasks
//! 0xFFFF_FF80_0000_0000..      TTBR1: everything physical, at
//!                              KERNEL_OFFSET + physical address. The
//!                              kernel is linked to run here.
//! ```

pub const PAGE_SIZE: usize = 4096;

/// Where physical address 0 appears in the kernel's (TTBR1) half. Must
/// match `KERNEL_OFFSET` in linker.ld and arch/boot.s.
pub const KERNEL_OFFSET: usize = 0xFFFF_FF80_0000_0000;

/// Physical ranges of device registers, mapped as device memory.
#[cfg(not(feature = "pi5"))]
pub const MMIO: &[(usize, usize)] = &[(0x0800_0000, 0x4000_0000)];
#[cfg(feature = "pi5")]
pub const MMIO: &[(usize, usize)] = &[
    (0x10_0012_0000, 0x10_0013_0000),   // the PCIe controller RP1 is on (USB DMA setup)
    (0x10_00ff_f000, 0x10_0100_0000),   // SD card slot's SDHCI
    (0x10_7c00_0000, 0x10_8000_0000),   // mailbox, debug UART, GIC
    (0x1c_0000_0000, 0x1c_0040_0000),   // RP1: the GPIO 14/15 UART
];

pub const RAM_START: usize = 0x4000_0000;
#[cfg(not(feature = "pi5"))]
pub const RAM_END: usize = 0x6000_0000;
#[cfg(feature = "pi5")]
pub const RAM_END: usize = 0x8000_0000;

/// Where the bootloader starts, physically: where secondary cores (PSCI
/// CPU_ON) and restarting cores are sent. QEMU runs it from flash; the
/// Pi's firmware loads it at `kernel_address` (config.txt).
#[cfg(not(feature = "pi5"))]
pub const BOOT_ENTRY: usize = 0x0;
#[cfg(feature = "pi5")]
pub const BOOT_ENTRY: usize = 0x8_0000;

/// The page inside the bootloader image that messages to the Pi's
/// firmware go in (bootloader/boot.ld). Below 1 GiB, where the VideoCore
/// can reach it, and outside the RAM KOS manages.
#[cfg(feature = "pi5")]
pub const MAILBOX_PAGE: usize = BOOT_ENTRY + 0x1000;

/// How many cores the board has. Core roles: see `arch::smp`.
#[cfg(not(feature = "pi5"))]
pub const CORES: usize = 5;
#[cfg(feature = "pi5")]
pub const CORES: usize = 4;

/// The heap's size at boot; it grows from there (`mm::allocator`).
pub const INITIAL_HEAP: usize = 32 * 1024 * 1024;
/// How much the heap grows by at a time, at least.
pub const HEAP_GROW: usize = 8 * 1024 * 1024;

/// The kernel virtual address of physical address `pa`.
#[inline]
pub const fn phys_to_virt(pa: usize) -> usize {
    pa + KERNEL_OFFSET
}

/// The physical address behind kernel or user virtual address `va`, for
/// handing buffers to devices. Kernel addresses are a fixed offset from
/// physical; low addresses (the boot stubs) are identity mapped. Program
/// addresses aren't handled: copy program data into the kernel first.
#[inline]
pub const fn virt_to_phys(va: usize) -> usize {
    if va >= KERNEL_OFFSET { va - KERNEL_OFFSET } else { va }
}
