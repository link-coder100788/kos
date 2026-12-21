use core::ptr::{read_volatile, write_volatile};

use crate::mm::layout::phys_to_virt;

const GIO_AON: usize = 0x10_7d51_7c00;
const DATA: usize = 0x04;
const IODIR: usize = 0x08;
const PIN: u32 = 1 << 9;

fn reg(offset: usize) -> *mut u32 {
    phys_to_virt(GIO_AON + offset) as *mut u32
}

pub fn init() {
    unsafe { write_volatile(reg(IODIR), read_volatile(reg(IODIR)) & !PIN); }
}

pub fn set(on: bool) {
    unsafe {
        let v = read_volatile(reg(DATA));
        write_volatile(reg(DATA), if on { v & !PIN } else { v | PIN });
    }
}

/// Busy-waits; safe anywhere, even mid-panic.
fn spin_ms(ms: u64) {
    let end = crate::arch::timer::deadline_after_ms(ms);
    while crate::arch::timer::now() < end {
        core::hint::spin_loop();
    }
}

/// Blinks `n` times, then pauses, so the count is easy to read
pub fn blink(n: u32) {
    for _ in 0..n {
        set(true);  spin_ms(200);
        set(false); spin_ms(300);
    }
    spin_ms(1000);
}

/// Repeats `n` blinks forever. For panics
pub fn blink_forever(n: u32) -> ! {
    loop { blink(n); }
}
