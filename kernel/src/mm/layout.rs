//! Memory layout.
//!
//! Physical memory (QEMU `virt`, with `-m 2G` by default; see below for
//! the Pi 5):
//!
//! ```text
//! 0x0000_0000 .. 0x0800_0000   flash (the bootloader runs from here)
//! 0x0800_0000 .. 0x4000_0000   MMIO: GIC, UART, fw_cfg, virtio, ...
//! 0x4000_0000 .. 0x4020_0000   DTB + boot stacks for every core
//! 0x4020_0000 .. _end          kernel image
//! _end        .. ram_end()     shared by the kernel heap and page frames:
//!                              the heap starts at _end (INITIAL_HEAP) and
//!                              grows up; mm::frame hands out frames for
//!                              page tables and programs from the top down
//! ```
//!
//! On a Raspberry Pi 5 (the `pi5` feature) RAM starts at 0, but the
//! firmware, TF-A, the device tree and the VideoCore's memory all live in
//! the first GiB, so KOS leaves it alone and uses 1-2 GiB, laid out as
//! above (`ram_end()` 0x8000_0000).
//!
//! Under QEMU, how much RAM there is comes from the device tree QEMU puts
//! at the start of RAM (its /memory node), read once at boot (`set_ram_end`):
//! up to 3 GiB, all of it below 4 GiB (`highmem=off`), so `RAM_MAX`. Its devices are far above RAM, at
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
/// The most RAM KOS can have: frame bitmaps and boot tables are sized for it.
#[cfg(not(feature = "pi5"))]
pub const RAM_MAX: usize = 0x1_0000_0000;
#[cfg(feature = "pi5")]
pub const RAM_MAX: usize = 0x8000_0000;
/// The Pi's, which `ram_end()` always is there.
pub const RAM_END: usize = 0x8000_0000;
/// Under QEMU, if the device tree can't be read: 512 MiB.
#[cfg(not(feature = "pi5"))]
const RAM_END_DEFAULT: usize = 0x6000_0000;

#[cfg(not(feature = "pi5"))]
static RAM_END_NOW: core::sync::atomic::AtomicUsize = core::sync::atomic::AtomicUsize::new(RAM_END_DEFAULT);

/// Where RAM ends (physical): what the kernel heap and page frames share.
#[cfg(not(feature = "pi5"))]
pub fn ram_end() -> usize {
    RAM_END_NOW.load(core::sync::atomic::Ordering::Relaxed)
}

#[cfg(feature = "pi5")]
pub fn ram_end() -> usize {
    RAM_END
}

/// Reads how much RAM QEMU gave KOS from the device tree at RAM_START (its
/// first /memory node's reg), once, before anything is mapped above
/// 1 GiB of RAM. Keeps the default if there's no device tree there.
#[cfg(not(feature = "pi5"))]
pub fn set_ram_end() {
    let dtb = phys_to_virt(RAM_START) as *const u8;
    let be32 = |off: usize| unsafe { u32::from_be_bytes(core::ptr::read_volatile(dtb.add(off) as *const [u8; 4])) } as usize;
    if be32(0) != 0xd00d_feed {
        log::warn!("no device tree at {:#x}: assuming {} MiB of RAM", RAM_START, (RAM_END_DEFAULT - RAM_START) >> 20);
        return;
    }
    let (total, structs, strings) = (be32(4), be32(8), be32(12));
    if total > 0x20_0000 {
        return;
    }
    // Walk the structure block: a node named memory@..., its "reg" property
    // (two cells of address and two of size, as QEMU's virt has).
    let name_at = |off: usize| -> &'static [u8] {
        let start = unsafe { dtb.add(off) };
        let mut n = 0;
        while n < 64 && unsafe { *start.add(n) } != 0 {
            n += 1;
        }
        unsafe { core::slice::from_raw_parts(start, n) }
    };
    let mut off = structs;
    let mut in_memory = false;
    while off + 4 <= total {
        match be32(off) {
            1 => {
                // FDT_BEGIN_NODE, then its name, padded to 4.
                let name = name_at(off + 4);
                in_memory = name.starts_with(b"memory");
                off += 4 + (name.len() + 1 + 3) / 4 * 4;
            }
            3 => {
                // FDT_PROP: length, name offset, then the value.
                let (len, nameoff) = (be32(off + 4), be32(off + 8));
                if in_memory && name_at(strings + nameoff) == b"reg" && len >= 16 {
                    let base = (be32(off + 12) << 32) | be32(off + 16);
                    let size = (be32(off + 20) << 32) | be32(off + 24);
                    let end = (base + size).min(RAM_MAX);
                    if base == RAM_START && end > RAM_START + 0x1000_0000 {
                        RAM_END_NOW.store(end & !(PAGE_SIZE - 1), core::sync::atomic::Ordering::Relaxed);
                    }
                    return;
                }
                off += 12 + (len + 3) / 4 * 4;
            }
            2 => {
                in_memory = false;
                off += 4;
            }
            4 => off += 4,
            _ => return,
        }
    }
}

#[cfg(feature = "pi5")]
pub fn set_ram_end() {}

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
