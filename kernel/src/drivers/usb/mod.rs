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
        let offsets = rp1_pcie::dma_offsets();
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

#[cfg(feature = "pi5")]
mod rp1_pcie {
    //! The BCM2712's PCIe controller that RP1 hangs off (pcie2, Linux's
    //! pcie-brcmstb driver). The firmware sets it up (pciex4_reset=0);
    //! USB needs RP1 to be allowed to master the bus, and an inbound
    //! window that turns RP1's addresses into ones for KOS's RAM.
    use alloc::vec::Vec;
    use core::ptr::{read_volatile, write_volatile};
    use crate::mm::layout::{phys_to_virt, RAM_END, RAM_START};

    const BASE: usize = 0x10_0012_0000;
    /// The config space of the device EXT_CFG_INDEX names (bus << 20 |
    /// device << 15 | function << 12).
    const EXT_CFG_DATA: usize = 0x8000;
    const EXT_CFG_INDEX: usize = 0x9000;
    /// Where Linux's device tree puts RAM for RP1 (dma-ranges).
    const LINUX_OFFSET: u64 = 0x10_0000_0000;

    fn r(off: usize) -> u32 {
        unsafe { read_volatile(phys_to_virt(BASE + off) as *const u32) }
    }
    fn w(off: usize, v: u32) {
        unsafe { write_volatile(phys_to_virt(BASE + off) as *mut u32, v) }
    }

    /// Inbound window n's registers: RC_BARn_CONFIG_LO/HI, and
    /// UBUS_BARn_CONFIG_REMAP lo/hi.
    fn window_regs(n: usize) -> (usize, usize) {
        if n <= 3 { (0x402c + (n - 1) * 8, 0x40ac + (n - 1) * 8) } else { (0x40d4 + (n - 4) * 8, 0x410c + (n - 4) * 8) }
    }

    fn decode_size(enc: u32) -> u64 {
        match enc {
            1..=21 => 1 << (enc + 15),
            0x1c..=0x1f => 1 << (enc - 0x1c + 12),
            _ => 0,
        }
    }

    /// Turns on Memory Space and Bus Master in a PCI command register.
    fn enable_master(what: &str, read: impl Fn() -> u32, write: impl Fn(u32)) {
        let cmd = read();
        log::info!("usb: PCIe {}: id/command {:#x}", what, cmd);
        if cmd & 0b110 != 0b110 {
            // Only the low half: the status half's bits clear when written.
            write((cmd & 0xffff) | 0b110);
            log::info!("usb: PCIe {}: bus mastering was off; command now {:#x}", what, read() & 0xffff);
        }
    }

    /// Gets RP1 ready to reach RAM, and returns the DMA offsets to try,
    /// best first.
    pub fn dma_offsets() -> Vec<u64> {
        enable_master("root port", || r(0x04), |v| w(0x04, v));
        w(EXT_CFG_INDEX, 1 << 20); // bus 1, device 0: RP1
        let id = r(EXT_CFG_DATA);
        log::info!("usb: PCIe bus 1: device {:04x}:{:04x}", id & 0xffff, id >> 16);
        if id & 0xffff == 0x1de4 {
            enable_master("RP1", || r(EXT_CFG_DATA + 4), |v| w(EXT_CFG_DATA + 4, v));
        }

        let mut offsets = Vec::new();
        let mut free = None;
        for n in 1..=10 {
            let (cfg, remap) = window_regs(n);
            let (lo, hi, rlo, rhi) = (r(cfg), r(cfg + 4), r(remap), r(remap + 4));
            let size = decode_size(lo & 0x1f);
            if size == 0 {
                if n <= 3 && free.is_none() {
                    free = Some(n);
                }
                continue;
            }
            let pci = (hi as u64) << 32 | (lo & !0xfff) as u64;
            let cpu = if rlo & 1 != 0 { (rhi as u64) << 32 | (rlo & !0xfff) as u64 } else { pci };
            let covers = cpu <= RAM_START as u64 && cpu + size >= RAM_END as u64;
            log::info!("usb: PCIe inbound window {}: PCI {:#x} -> CPU {:#x}, {} MiB{}", n, pci, cpu, size >> 20,
                if covers { ", covers KOS's RAM" } else { "" });
            if covers {
                offsets.push(pci.wrapping_sub(cpu));
            }
        }
        if offsets.is_empty() {
            match free {
                Some(n) => {
                    // PCI 0x10_0000_0000 -> CPU 0, 64 GiB, as Linux sets it.
                    let (cfg, remap) = window_regs(n);
                    w(cfg, LINUX_OFFSET as u32 | 21);
                    w(cfg + 4, (LINUX_OFFSET >> 32) as u32);
                    w(remap, 1);
                    w(remap + 4, 0);
                    log::info!("usb: no inbound window covers KOS's RAM; set up window {} (PCI {:#x} -> CPU 0)", n, LINUX_OFFSET);
                }
                None => log::warn!("usb: no inbound window covers KOS's RAM, and none is free"),
            }
            offsets.push(LINUX_OFFSET);
        }
        offsets.dedup();
        offsets
    }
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
