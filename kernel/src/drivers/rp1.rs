//! RP1, the Pi 5's I/O chip: what its USB and Ethernet drivers share.
//!
//! RP1 sits behind the BCM2712's PCIe controller (pcie2, Linux's
//! pcie-brcmstb driver), its peripherals at 0x1c_0000_0000 (RP1's own
//! 0x4000_0000, where the firmware leaves it with pciex4_reset=0). Devices
//! on it that read and write RAM themselves (USB, Ethernet) need RP1 to be
//! allowed to master the bus, and an inbound window that turns RP1's
//! addresses into ones for KOS's RAM (`dma_offsets`). This file also has
//! just enough of RP1's GPIO and clock blocks for the Ethernet PHY.

use alloc::vec::Vec;
use core::ptr::{read_volatile, write_volatile};
use crate::mm::layout::{phys_to_virt, RAM_END, RAM_START};
use crate::std::lock::mutex::Mutex;

/// Where RP1's peripherals start (RP1 address 0x4000_0000).
pub const BASE: usize = 0x1c_0000_0000;

fn rd(addr: usize) -> u32 {
    unsafe { read_volatile(phys_to_virt(addr) as *const u32) }
}
fn wr(addr: usize, v: u32) {
    unsafe { write_volatile(phys_to_virt(addr) as *mut u32, v) }
}

// ---- PCIe: bus mastering and the inbound window ---------------------------------

const PCIE: usize = 0x10_0012_0000;
/// The config space of the device EXT_CFG_INDEX names (bus << 20 |
/// device << 15 | function << 12).
const EXT_CFG_DATA: usize = 0x8000;
const EXT_CFG_INDEX: usize = 0x9000;
/// Where Linux's device tree puts RAM for RP1 (dma-ranges).
const LINUX_OFFSET: u64 = 0x10_0000_0000;

fn r(off: usize) -> u32 {
    rd(PCIE + off)
}
fn w(off: usize, v: u32) {
    wr(PCIE + off, v)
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
    log::info!("rp1: PCIe {}: id/command {:#x}", what, cmd);
    if cmd & 0b110 != 0b110 {
        // Only the low half: the status half's bits clear when written.
        write((cmd & 0xffff) | 0b110);
        log::info!("rp1: PCIe {}: bus mastering was off; command now {:#x}", what, read() & 0xffff);
    }
}

static OFFSETS: Mutex<Option<Vec<u64>>> = Mutex::new(None);

/// Gets RP1 ready to reach RAM (the first time), and returns the DMA
/// offsets to try, best first: what to add to a physical address to get
/// the address an RP1 device reaches it at.
pub fn dma_offsets() -> Vec<u64> {
    let mut cached = OFFSETS.lock();
    if let Some(o) = &*cached {
        return o.clone();
    }
    let o = find_dma_offsets();
    *cached = Some(o.clone());
    o
}

fn find_dma_offsets() -> Vec<u64> {
    enable_master("root port", || r(0x04), |v| w(0x04, v));
    w(EXT_CFG_INDEX, 1 << 20); // bus 1, device 0: RP1
    let id = r(EXT_CFG_DATA);
    log::info!("rp1: PCIe bus 1: device {:04x}:{:04x}", id & 0xffff, id >> 16);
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
        log::info!("rp1: PCIe inbound window {}: PCI {:#x} -> CPU {:#x}, {} MiB{}", n, pci, cpu, size >> 20,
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
                log::info!("rp1: no inbound window covers KOS's RAM; set up window {} (PCI {:#x} -> CPU 0)", n, LINUX_OFFSET);
            }
            None => log::warn!("rp1: no inbound window covers KOS's RAM, and none is free"),
        }
        offsets.push(LINUX_OFFSET);
    }
    offsets.dedup();
    offsets
}

// ---- GPIO (Linux's pinctrl-rp1.c) -------------------------------------------------

const IO_BANK: usize = BASE + 0xd_0000;
const SYS_RIO: usize = BASE + 0xe_0000;
const PADS: usize = BASE + 0xf_0000;
const RIO_OUT: usize = 0x00;
const RIO_OE: usize = 0x04;
const SET: usize = 0x2000;
const CLR: usize = 0x3000;
/// CTRL's FUNCSEL value for "software GPIO" (through SYS_RIO).
const FSEL_GPIO: u32 = 5;
const PAD_IN_ENABLE: u32 = 1 << 6;
const PAD_OUT_DISABLE: u32 = 1 << 7;

/// (bank offset, pin within the bank) for GPIO `pin`: banks of 28, 6 and
/// 20 pins, 0x4000 apart.
fn bank(pin: u32) -> (usize, u32) {
    match pin {
        0..=27 => (0, pin),
        28..=33 => (0x4000, pin - 28),
        _ => (0x8000, pin - 34),
    }
}

/// Makes GPIO `pin` a software-driven output at `high`.
pub fn gpio_output(pin: u32, high: bool) {
    let (b, n) = bank(pin);
    let bit = 1 << n;
    // Value, direction, then hand the pin to software (Linux's order).
    wr(SYS_RIO + b + RIO_OUT + if high { SET } else { CLR }, bit);
    wr(SYS_RIO + b + RIO_OE + SET, bit);
    let pad = PADS + b + 4 + 4 * n as usize;
    wr(pad, (rd(pad) | PAD_IN_ENABLE) & !PAD_OUT_DISABLE);
    let ctrl = IO_BANK + b + 8 * n as usize + 4;
    // FUNCSEL, with OUTOVER/OEOVER left at "from the peripheral".
    wr(ctrl, (rd(ctrl) & !0xf01f) | FSEL_GPIO);
}

/// Sets output GPIO `pin`.
pub fn gpio_set(pin: u32, high: bool) {
    let (b, n) = bank(pin);
    wr(SYS_RIO + b + RIO_OUT + if high { SET } else { CLR }, 1 << n);
}

// ---- clocks (Linux's clk-rp1.c) ---------------------------------------------------

const CLOCKS: usize = BASE + 0x1_8000;
const CLK_ENABLE: u32 = 1 << 11;
const AUXSRC_SHIFT: u32 = 5;
const AUXSRC_MASK: u32 = 0x3e0;
/// CTRL's SRC field: take the aux source.
const AUX_SEL: u32 = 1;

/// Makes sure the clock whose CTRL register is at `ctrl` (DIV_INT right
/// after it) is running; if it isn't, runs it from aux source `auxsrc`
/// divided by `div`. Logs what it found.
pub fn clock_on(name: &str, ctrl: usize, auxsrc: u32, div: u32) {
    let ctrl = CLOCKS + ctrl;
    let before = rd(ctrl);
    if before & CLK_ENABLE != 0 {
        log::info!("rp1: clock {} running (ctrl {:#x}, div {:#x})", name, before, rd(ctrl + 4));
        return;
    }
    wr(ctrl + 4, div); // DIV_INT: the integer divider
    wr(ctrl, (before & !(AUXSRC_MASK | 0x3)) | auxsrc << AUXSRC_SHIFT | AUX_SEL);
    wr(ctrl, rd(ctrl) | CLK_ENABLE);
    log::info!("rp1: clock {} was off (ctrl {:#x}); now ctrl {:#x}, div {:#x}", name, before, rd(ctrl), rd(ctrl + 4));
}
