//! Cache maintenance for memory a device reads or writes itself.
//!
//! Devices that don't snoop the CPU's caches (RP1 on the Pi 5 sits behind
//! PCIe) need `clean` before they read memory the CPU wrote, and
//! `invalidate` before the CPU reads what they wrote. Under QEMU both are
//! harmless.

const LINE: usize = 64;

fn each_line(addr: usize, len: usize, f: impl Fn(usize)) {
    let mut a = addr & !(LINE - 1);
    while a < addr + len {
        f(a);
        a += LINE;
    }
    unsafe { core::arch::asm!("dsb sy") };
}

/// Writes the CPU's cached copy of [addr, addr + len) out to RAM and
/// drops it, so the device reads what the CPU wrote, and the CPU next
/// reads what the device wrote.
pub fn clean(addr: usize, len: usize) {
    each_line(addr, len, |a| unsafe { core::arch::asm!("dc civac, {}", in(reg) a) });
}

/// The same (clean + invalidate is safe both ways): before reading what
/// the device wrote.
pub fn invalidate(addr: usize, len: usize) {
    clean(addr, len)
}
