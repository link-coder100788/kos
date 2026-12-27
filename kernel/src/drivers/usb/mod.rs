//! USB: xHCI host controllers with keyboards and mice on them.
//!
//! Where the controllers are:
//! - QEMU `virt`: on PCIe (`-device qemu-xhci`), found by scanning bus 0 of
//!   its config space (ECAM); KOS is the firmware there, so it places the
//!   controller's registers (BAR 0) itself.
//! - Raspberry Pi 5: RP1's two Synopsys DWC3 controllers (the four USB
//!   ports; on a CM5's IO board, its two). RP1 sits behind PCIe at
//!   0x1c_0000_0000 (where the firmware leaves it), and reaches RAM at
//!   0x10_0000_0000 + the physical address (the device tree's dma-ranges).
//!
//! One kernel task polls every controller; nothing uses interrupts.

mod hid;
mod xhci;

use alloc::vec::Vec;
use crate::mm::layout::phys_to_virt;
use crate::scheduler;
use xhci::Controller;

/// How often the controllers are looked at, in ms (reports come every
/// 8-10 ms from most keyboards and mice).
const POLL_MS: u64 = 8;

#[cfg(not(feature = "pi5"))]
mod pci {
    //! Just enough PCIe for QEMU's `virt` (with highmem=off).
    use core::ptr::{read_volatile, write_volatile};
    use crate::mm::layout::phys_to_virt;

    const ECAM: usize = 0x3f00_0000;
    /// The 32-bit memory window BARs go in.
    const MMIO_WINDOW: usize = 0x1000_0000;
    const XHCI_CLASS: u32 = 0x0c_03_30;

    fn cfg(dev: usize, offset: usize) -> *mut u32 {
        phys_to_virt(ECAM + (dev << 15) + offset) as *mut u32
    }

    /// Finds the xHCI controllers on bus 0 and gives each a place for its
    /// registers; returns their physical addresses.
    pub fn xhci_controllers() -> alloc::vec::Vec<usize> {
        let mut found = alloc::vec::Vec::new();
        for dev in 0..32 {
            let id = unsafe { read_volatile(cfg(dev, 0)) };
            if id & 0xffff == 0xffff {
                continue;
            }
            let class = unsafe { read_volatile(cfg(dev, 8)) } >> 8;
            if class != XHCI_CLASS {
                continue;
            }
            // 1 MiB apart is plenty for any controller's registers.
            let base = MMIO_WINDOW + found.len() * 0x10_0000;
            unsafe {
                let bar0 = read_volatile(cfg(dev, 0x10));
                write_volatile(cfg(dev, 0x10), base as u32);
                if bar0 & 0b110 == 0b100 {
                    // 64-bit BAR: the high half is in BAR 1.
                    write_volatile(cfg(dev, 0x14), 0);
                }
                // Memory space and bus mastering on.
                let cmd = read_volatile(cfg(dev, 4));
                write_volatile(cfg(dev, 4), cmd | 0b110);
            }
            log::info!("usb: xHCI {:04x}:{:04x} at PCI 00:{:02x}.0, registers at {:#x}", id & 0xffff, id >> 16, dev, base);
            found.push(base);
        }
        found
    }
}

/// Finds and starts the controllers.
fn controllers() -> Vec<Controller> {
    let mut out = Vec::new();
    #[cfg(not(feature = "pi5"))]
    for (i, base) in pci::xhci_controllers().into_iter().enumerate() {
        let name = if i == 0 { "usb0" } else { "usb1" };
        out.extend(Controller::new(name, phys_to_virt(base), 0));
    }
    #[cfg(feature = "pi5")]
    {
        let offsets = crate::drivers::rp1::dma_offsets();
        for (name, base) in [("usb0", 0x1c_0020_0000usize), ("usb1", 0x1c_0030_0000)] {
            let regs = phys_to_virt(base);
            if !dwc3_host_mode(name, regs) {
                continue;
            }
            // The first offset the controller answers a command through.
            if let Some(c) = offsets.iter().find_map(|&off| Controller::new(name, regs, off)) {
                out.push(c);
            }
        }
    }
    out
}

/// Puts a DWC3 core in host mode. Its own registers sit after the xHCI
/// ones; false if there's no DWC3 there.
#[cfg(feature = "pi5")]
fn dwc3_host_mode(name: &str, regs: usize) -> bool {
    use core::ptr::{read_volatile, write_volatile};
    const GCTL: usize = 0xc110;
    const GSNPSID: usize = 0xc120;
    let id = unsafe { read_volatile((regs + GSNPSID) as *const u32) };
    // "U3" (0x5533) in the top half: a DWC_usb3; "3." (0x3331) for DWC_usb31.
    if id >> 16 != 0x5533 && id >> 16 != 0x3331 {
        log::warn!("{}: no DWC3 USB controller (GSNPSID {:#x})", name, id);
        return false;
    }
    unsafe {
        let gctl = read_volatile((regs + GCTL) as *const u32);
        // PRTCAPDIR (bits 13:12) = 1: host.
        write_volatile((regs + GCTL) as *mut u32, (gctl & !(3 << 12)) | 1 << 12);
        log::info!("{}: DWC3 {:#x}, GCTL {:#x} -> host", name, id, gctl);
    }
    true
}

extern "C" fn usb_task() -> ! {
    let mut controllers = controllers();
    if controllers.is_empty() {
        log::info!("usb: no controllers");
    }
    loop {
        for c in &mut controllers {
            c.poll();
        }
        scheduler::wait::sleep_ms(if controllers.is_empty() { 3_600_000 } else { POLL_MS });
    }
}

/// How many USB keyboards and mice are plugged in and working.
#[cfg_attr(not(feature = "test"), allow(dead_code))]
pub fn input_devices() -> usize {
    hid::ATTACHED.load(core::sync::atomic::Ordering::Relaxed)
}

/// Starts the USB task, which finds the controllers.
pub fn init() {
    scheduler::spawn("usb", usb_task);
}
