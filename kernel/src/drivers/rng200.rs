//! The BCM2712's hardware random number generator ("rng200", the device
//! tree's `brcm,bcm2711-rng200`), for the Pi 5, whose Cortex-A76 cores
//! have no `RNDR`. It only seeds `rand`'s ChaCha20, so speed doesn't
//! matter.
//!
//! It fills a FIFO of 32-bit words from a noise source; `FIFO_COUNT`'s
//! low byte says how many are ready. Turning it on is a reset (both the
//! RNG and its bit generator) and then setting the enable bit, the way
//! Linux's iproc-rng200 driver does it.

use core::ptr::{read_volatile, write_volatile};
use core::sync::atomic::{AtomicBool, Ordering};
use crate::arch::timer;
use crate::mm::layout::phys_to_virt;

const BASE: usize = 0x10_7d20_8000;
const CTRL: usize = 0x00;
const RNG_SOFT_RESET: usize = 0x04;
const RBG_SOFT_RESET: usize = 0x08;
const INT_STATUS: usize = 0x18;
const FIFO_DATA: usize = 0x20;
const FIFO_COUNT: usize = 0x24;

const CTRL_RBGEN_MASK: u32 = 0x1FFF;
const CTRL_RBGEN_ENABLE: u32 = 1;
/// The noise source failed a health test or locked up: start it over.
const INT_FAILED: u32 = (1 << 31) | (1 << 5);
const TIMEOUT_MS: u64 = 1000;

static PRESENT: AtomicBool = AtomicBool::new(false);

fn read(reg: usize) -> u32 {
    unsafe { read_volatile(phys_to_virt(BASE + reg) as *const u32) }
}

fn write(reg: usize, val: u32) {
    unsafe { write_volatile(phys_to_virt(BASE + reg) as *mut u32, val) }
}

fn set_enabled(on: bool) {
    let ctrl = read(CTRL) & !CTRL_RBGEN_MASK;
    write(CTRL, if on { ctrl | CTRL_RBGEN_ENABLE } else { ctrl });
}

fn restart() {
    set_enabled(false);
    write(INT_STATUS, 0xFFFF_FFFF);
    write(RBG_SOFT_RESET, read(RBG_SOFT_RESET) | 1);
    write(RNG_SOFT_RESET, read(RNG_SOFT_RESET) | 1);
    write(RNG_SOFT_RESET, read(RNG_SOFT_RESET) & !1);
    write(RBG_SOFT_RESET, read(RBG_SOFT_RESET) & !1);
    set_enabled(true);
}

/// Starts it, and keeps it only if a word comes out.
pub fn init() {
    restart();
    let mut word = [0u8; 4];
    PRESENT.store(true, Ordering::Release);
    if !read_bytes(&mut word) {
        PRESENT.store(false, Ordering::Release);
        log::warn!("rng200: the hardware RNG gave nothing");
    }
}

pub fn present() -> bool {
    PRESENT.load(Ordering::Acquire)
}

/// Fills `buf` from the FIFO. False if it stays empty for a second.
pub fn fill(buf: &mut [u8]) -> bool {
    present() && read_bytes(buf)
}

fn read_bytes(buf: &mut [u8]) -> bool {
    let deadline = timer::deadline_after_ms(TIMEOUT_MS);
    for chunk in buf.chunks_mut(4) {
        loop {
            if read(INT_STATUS) & INT_FAILED != 0 {
                restart();
            }
            if read(FIFO_COUNT) & 0xFF != 0 {
                break;
            }
            if timer::now() >= deadline {
                return false;
            }
            core::hint::spin_loop();
        }
        chunk.copy_from_slice(&read(FIFO_DATA).to_le_bytes()[..chunk.len()]);
    }
    true
}
