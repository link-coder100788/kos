#![no_main]
#![no_std]

use core::arch::{asm, global_asm};
use core::panic::PanicInfo;
use core::ptr::write_volatile;
use core::mem::transmute;

global_asm!(include_str!("boot.s"));

#[repr(align(16))]
struct AlignedPayload {
    data: [u8; include_bytes!(concat!(env!("CARGO_MANIFEST_DIR"), "/../build/kernel.bin")).len()],
}

static KERNEL_PAYLOAD: AlignedPayload = AlignedPayload {
    data: *include_bytes!(concat!(env!("CARGO_MANIFEST_DIR"), "/../build/kernel.bin")),
};

/// The firmware mailbox page (see boot.ld). Only the kernel uses it.
#[cfg(feature = "pi5")]
#[unsafe(link_section = ".mailbox")]
#[used]
static MAILBOX: [u8; 4096] = [0; 4096];

const KERNEL_LOAD_ADDRESS: *mut u8 = 0x40200000 as *mut u8;

/// The console UART (the kernel's drivers::uart::BASE).
#[cfg(not(feature = "pi5"))]
const UART: *mut u32 = 0x0900_0000 as *mut u32;
#[cfg(all(feature = "pi5", not(feature = "pi5-debug-uart")))]
const UART: *mut u32 = 0x1f_0003_0000 as *mut u32;
#[cfg(feature = "pi5-debug-uart")]
const UART: *mut u32 = 0x10_7d00_1000 as *mut u32;

unsafe extern "C" { fn _start(); }

#[unsafe(no_mangle)] pub extern "C" fn bootloader_main() -> ! {
    local_keep(_start);
    unsafe { write_volatile(UART, b'`' as u32); }
    unsafe {
        // The MMU is off, so all memory is device memory, where real
        // hardware (unlike QEMU) faults on unaligned accesses: copy in
        // aligned 8-byte words. Both ends are 16-byte aligned, and
        // rounding the length up only copies a few bytes past the end.
        let words = KERNEL_PAYLOAD.data.len().div_ceil(8);
        let src = KERNEL_PAYLOAD.data.as_ptr() as *const u64;
        let dst = KERNEL_LOAD_ADDRESS as *mut u64;
        for i in 0..words {
            write_volatile(dst.add(i), core::ptr::read_volatile(src.add(i)));
        }
        asm!("dsb sy", "ic iallu", "dsb sy", "isb");
        let kernel_entry: extern "C" fn() -> ! = transmute(KERNEL_LOAD_ADDRESS);
        write_volatile(UART, b'!' as u32);
        kernel_entry();
    }
}

fn local_keep(_f: unsafe extern "C" fn()) {
    core::hint::black_box(_f);
}

#[panic_handler] fn panic(_info: &PanicInfo) -> ! {
    unsafe { write_volatile(UART, b'*' as u32); }
    loop {}
}
