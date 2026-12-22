//! An xHCI USB host controller, polled (no interrupts).
//!
//! Enough to run keyboards and mice plugged straight into its ports: it
//! resets the controller, gives it a command ring and one event ring, and
//! for each connected port enables a slot, addresses the device, reads its
//! descriptors and, for each HID boot interface, configures its interrupt
//! IN endpoint and keeps a transfer queued on it. Plugging and unplugging
//! later is noticed through port status change events. Hubs aren't
//! supported.
//!
//! Everything the controller reads or writes in memory (rings, contexts,
//! buffers) is in whole pages from `frame`. The controller may not snoop
//! the CPU's caches (RP1 on the Pi 5 sits behind PCIe), so `dma::clean`
//! goes before the controller reads memory and `dma::invalidate` before
//! the CPU reads what it wrote. And the controller may see RAM at a
//! different address (`dma_offset`: RP1 sees it 64 GiB up).

use alloc::vec::Vec;
use core::ptr::{read_volatile, write_volatile};
use crate::arch::timer;
use crate::mm::frame;
use crate::mm::layout::phys_to_virt;
use super::hid::{self, Hid};

// ---- registers ---------------------------------------------------------------------

// Capability registers.
const CAPLENGTH: usize = 0x00;
const HCSPARAMS1: usize = 0x04;
const HCSPARAMS2: usize = 0x08;
const HCCPARAMS1: usize = 0x10;
const DBOFF: usize = 0x14;
const RTSOFF: usize = 0x18;

// Operational registers (at CAPLENGTH).
const USBCMD: usize = 0x00;
const USBSTS: usize = 0x04;
const CRCR: usize = 0x18;
const DCBAAP: usize = 0x30;
const CONFIG: usize = 0x38;
const PORTSC: usize = 0x400;

const CMD_RUN: u32 = 1 << 0;
const CMD_RESET: u32 = 1 << 1;
const STS_HALTED: u32 = 1 << 0;
const STS_NOT_READY: u32 = 1 << 11;

// PORTSC bits.
const PORT_CONNECTED: u32 = 1 << 0;
const PORT_ENABLED: u32 = 1 << 1;
const PORT_RESET: u32 = 1 << 4;
const PORT_POWER: u32 = 1 << 9;
/// The write-1-to-clear change bits (CSC, PEC, WRC, OCC, PRC, PLC, CEC).
const PORT_CHANGES: u32 = 0x7f << 17;
const PORT_RESET_CHANGE: u32 = 1 << 21;

// Interrupter 0's registers (runtime base + 0x20).
const IMAN: usize = 0x20;
const ERSTSZ: usize = 0x28;
const ERSTBA: usize = 0x30;
const ERDP: usize = 0x38;
const ERDP_BUSY: u64 = 1 << 3;

// ---- TRBs ------------------------------------------------------------------------

const TRB_NORMAL: u32 = 1;
const TRB_SETUP: u32 = 2;
const TRB_DATA: u32 = 3;
const TRB_STATUS: u32 = 4;
const TRB_LINK: u32 = 6;
const TRB_ENABLE_SLOT: u32 = 9;
const TRB_DISABLE_SLOT: u32 = 10;
const TRB_ADDRESS_DEVICE: u32 = 11;
const TRB_CONFIGURE_EP: u32 = 12;
const TRB_EVALUATE_CONTEXT: u32 = 13;
const TRB_NOOP_COMMAND: u32 = 23;
const TRB_TRANSFER_EVENT: u32 = 32;
const TRB_COMMAND_DONE: u32 = 33;
const TRB_PORT_CHANGE: u32 = 34;

const CYCLE: u32 = 1 << 0;
const TOGGLE_CYCLE: u32 = 1 << 1;
const ISP: u32 = 1 << 2;
const IOC: u32 = 1 << 5;
const IDT: u32 = 1 << 6;
const DIR_IN: u32 = 1 << 16;

const CC_SUCCESS: u32 = 1;
const CC_SHORT_PACKET: u32 = 13;

/// TRBs per ring page (the last is the link back to the start).
const RING_TRBS: usize = 256;

#[derive(Clone, Copy, Debug)]
#[repr(C)]
struct Trb {
    param: u64,
    status: u32,
    control: u32,
}

impl Trb {
    fn kind(&self) -> u32 {
        (self.control >> 10) & 0x3f
    }
    fn code(&self) -> u32 {
        self.status >> 24
    }
    fn slot(&self) -> u8 {
        (self.control >> 24) as u8
    }
}

/// Cache maintenance for memory the controller reads or writes.
mod dma {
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
    /// drops it, so the controller reads what the CPU wrote, and the CPU
    /// next reads what the controller wrote.
    pub fn clean(addr: usize, len: usize) {
        each_line(addr, len, |a| unsafe { core::arch::asm!("dc civac, {}", in(reg) a) });
    }

    /// The same (clean + invalidate is safe both ways): before reading
    /// what the controller wrote.
    pub fn invalidate(addr: usize, len: usize) {
        clean(addr, len)
    }
}

/// A page of memory the controller uses.
struct Page {
    phys: usize,
}

impl Page {
    fn new() -> Option<Self> {
        let phys = frame::alloc_zeroed()?;
        dma::clean(phys_to_virt(phys), 4096);
        Some(Self { phys })
    }
    fn virt(&self) -> usize {
        phys_to_virt(self.phys)
    }
}

impl Drop for Page {
    fn drop(&mut self) {
        frame::free(self.phys);
    }
}

/// A producer ring (commands, or one endpoint's transfers).
struct Ring {
    page: Page,
    next: usize,
    cycle: u32,
}

impl Ring {
    fn new(dma_offset: u64) -> Option<Self> {
        let page = Page::new()?;
        let ring = Self { page, next: 0, cycle: 1 };
        // The last TRB links back to the first and flips the cycle bit.
        let link = Trb { param: ring.page.phys as u64 + dma_offset, status: 0, control: TRB_LINK << 10 | TOGGLE_CYCLE };
        ring.write(RING_TRBS - 1, link);
        Some(ring)
    }

    fn trb_addr(&self, i: usize) -> usize {
        self.page.virt() + i * 16
    }

    fn write(&self, i: usize, trb: Trb) {
        let p = self.trb_addr(i) as *mut u32;
        unsafe {
            write_volatile(p as *mut u64, trb.param);
            write_volatile(p.add(2), trb.status);
            // The control word (with the cycle bit) last.
            write_volatile(p.add(3), trb.control);
        }
        dma::clean(self.trb_addr(i), 16);
    }

    /// Puts `trb` on the ring (setting its cycle bit); returns its address
    /// as the controller sees it (for matching the event that answers it).
    fn push(&mut self, mut trb: Trb, dma_offset: u64) -> u64 {
        trb.control = (trb.control & !CYCLE) | self.cycle;
        let i = self.next;
        self.write(i, trb);
        let addr = self.page.phys as u64 + dma_offset + i as u64 * 16;
        self.next += 1;
        if self.next == RING_TRBS - 1 {
            // Hand the link TRB over with the current cycle, then flip.
            let link = Trb { param: self.page.phys as u64 + dma_offset, status: 0, control: TRB_LINK << 10 | TOGGLE_CYCLE | self.cycle };
            self.write(RING_TRBS - 1, link);
            self.next = 0;
            self.cycle ^= 1;
        }
        addr
    }

    fn start(&self, dma_offset: u64) -> u64 {
        self.page.phys as u64 + dma_offset
    }
}

// ---- devices ---------------------------------------------------------------------

/// A device in a slot.
struct Device {
    slot: u8,
    port: u8,
    speed: u32,
    /// Its input context (what we ask for) and output context (what the
    /// controller keeps; the DCBAA points at it).
    input: Page,
    output: Page,
    ep0: Ring,
    /// A page for control transfers' data.
    buf: Page,
    /// The HID interfaces it has, each with its own ring and report
    /// buffer.
    hids: Vec<HidEndpoint>,
}

struct HidEndpoint {
    /// Device Context Index: endpoint number * 2 + 1 (IN).
    dci: u8,
    max_packet: u16,
    ring: Ring,
    buf: Page,
    hid: Hid,
}

/// What the device descriptors told us about a HID boot interface.
struct HidInterface {
    interface: u8,
    protocol: u8,
    endpoint: u8,
    max_packet: u16,
    interval: u8,
}

pub struct Controller {
    name: &'static str,
    op: usize,
    rt: usize,
    db: usize,
    dma_offset: u64,
    ports: u8,
    /// Context size: 32 or 64 bytes (HCCPARAMS1.CSZ).
    ctx: usize,
    dcbaa: Page,
    _scratch: Vec<Page>,
    commands: Ring,
    events: Page,
    _erst: Page,
    event_next: usize,
    event_cycle: u32,
    devices: Vec<Device>,
    /// Ports whose status changed, to look at.
    changed: u32,
}

fn rd(addr: usize) -> u32 {
    unsafe { read_volatile(addr as *const u32) }
}

fn wr(addr: usize, v: u32) {
    unsafe { write_volatile(addr as *mut u32, v) }
}

fn wr64(addr: usize, v: u64) {
    wr(addr, v as u32);
    wr(addr + 4, (v >> 32) as u32);
}

/// Waits up to `ms` for `done()`.
fn wait(ms: u64, mut done: impl FnMut() -> bool) -> bool {
    let deadline = timer::deadline_after_ms(ms);
    while !done() {
        if timer::passed(deadline) {
            return false;
        }
        core::hint::spin_loop();
    }
    true
}

impl Controller {
    /// Resets and starts the controller whose registers are at kernel
    /// address `base`.
    pub fn new(name: &'static str, base: usize, dma_offset: u64) -> Option<Self> {
        let cap = base;
        let caplength = rd(cap + CAPLENGTH) & 0xff;
        let version = rd(cap + CAPLENGTH) >> 16;
        if caplength == 0 || caplength == 0xff {
            log::warn!("{}: no xHCI registers at {:#x}", name, base);
            return None;
        }
        let op = base + caplength as usize;
        let rt = base + (rd(cap + RTSOFF) & !0x1f) as usize;
        let db = base + (rd(cap + DBOFF) & !0x3) as usize;
        let params1 = rd(cap + HCSPARAMS1);
        let params2 = rd(cap + HCSPARAMS2);
        let ctx = if rd(cap + HCCPARAMS1) & (1 << 2) != 0 { 64 } else { 32 };
        let slots = (params1 & 0xff).min(32) as u8;
        let ports = (params1 >> 24) as u8;

        // Stop it, then reset it.
        wr(op + USBCMD, rd(op + USBCMD) & !CMD_RUN);
        if !wait(100, || rd(op + USBSTS) & STS_HALTED != 0) {
            log::warn!("{}: didn't stop", name);
        }
        wr(op + USBCMD, CMD_RESET);
        if !wait(1000, || rd(op + USBCMD) & CMD_RESET == 0 && rd(op + USBSTS) & STS_NOT_READY == 0) {
            log::warn!("{}: didn't come out of reset (USBSTS {:#x})", name, rd(op + USBSTS));
            return None;
        }

        let dcbaa = Page::new()?;
        // Scratchpad pages the controller asked for.
        let scratch_count = (((params2 >> 21) & 0x1f) << 5 | (params2 >> 27)) as usize;
        let mut scratch = Vec::new();
        if scratch_count > 0 {
            let array = Page::new()?;
            for i in 0..scratch_count.min(512) {
                let page = Page::new()?;
                unsafe { write_volatile((array.virt() as *mut u64).add(i), page.phys as u64 + dma_offset) };
                scratch.push(page);
            }
            dma::clean(array.virt(), 4096);
            unsafe { write_volatile(dcbaa.virt() as *mut u64, array.phys as u64 + dma_offset) };
            dma::clean(dcbaa.virt(), 8);
            scratch.push(array);
        }

        let commands = Ring::new(dma_offset)?;
        let events = Page::new()?;
        let erst = Page::new()?;
        unsafe {
            write_volatile(erst.virt() as *mut u64, events.phys as u64 + dma_offset);
            write_volatile((erst.virt() + 8) as *mut u32, RING_TRBS as u32);
        }
        dma::clean(erst.virt(), 16);

        wr(op + CONFIG, slots as u32);
        wr64(op + DCBAAP, dcbaa.phys as u64 + dma_offset);
        wr64(op + CRCR, commands.start(dma_offset) | 1);
        wr(rt + ERSTSZ, 1);
        wr64(rt + ERDP, events.phys as u64 + dma_offset);
        wr64(rt + ERSTBA, erst.phys as u64 + dma_offset);
        // No interrupts: the event ring is polled.
        wr(rt + IMAN, 0);
        wr(op + USBCMD, CMD_RUN);
        if !wait(100, || rd(op + USBSTS) & STS_HALTED == 0) {
            log::warn!("{}: didn't start (USBSTS {:#x})", name, rd(op + USBSTS));
            return None;
        }
        log::info!("{}: xHCI {:x}.{:02x}, {} ports, {} slots, {}-byte contexts, {} scratchpad pages",
            name, version >> 8, version & 0xff, ports, slots, ctx, scratch_count);

        let mut c = Controller {
            name, op, rt, db, dma_offset, ports, ctx, dcbaa, _scratch: scratch, commands, events, _erst: erst,
            event_next: 0, event_cycle: 1, devices: Vec::new(), changed: 0,
        };
        // Power every port, and look at them all once.
        for port in 1..=c.ports {
            let sc = c.portsc(port);
            if sc & PORT_POWER == 0 {
                c.write_portsc(port, sc | PORT_POWER);
            }
        }
        // A command that does nothing: its answer shows the controller can
        // reach our memory (if not, dma_offset or the cache handling is
        // wrong, and nothing else will work either).
        if let Err(code) = c.command(Trb { param: 0, status: 0, control: TRB_NOOP_COMMAND << 10 }) {
            log::warn!("{}: no answer to a no-op command (code {}, USBSTS {:#x}); it can't reach memory at offset {:#x}",
                name, code, rd(c.op + USBSTS), dma_offset);
            return None;
        }
        c.changed = if c.ports >= 32 { u32::MAX } else { (1u32 << c.ports) - 1 };
        Some(c)
    }

    fn portsc_addr(&self, port: u8) -> usize {
        self.op + PORTSC + 0x10 * (port as usize - 1)
    }

    fn portsc(&self, port: u8) -> u32 {
        rd(self.portsc_addr(port))
    }

    /// Writes PORTSC without clearing change bits or disabling the port by
    /// accident (both are write-1-to-clear).
    fn write_portsc(&self, port: u8, v: u32) {
        wr(self.portsc_addr(port), v & !(PORT_ENABLED | PORT_CHANGES));
    }

    fn clear_port_changes(&self, port: u8) {
        let sc = self.portsc(port);
        wr(self.portsc_addr(port), (sc & !PORT_ENABLED & !PORT_CHANGES) | (sc & PORT_CHANGES));
    }

    fn ring_doorbell(&self, slot: u8, target: u8) {
        unsafe { core::arch::asm!("dsb sy") };
        wr(self.db + 4 * slot as usize, target as u32);
    }

    // ---- events --------------------------------------------------------------------

    /// The next event, if the controller has written one.
    fn next_event(&mut self) -> Option<Trb> {
        let addr = self.events.virt() + self.event_next * 16;
        dma::invalidate(addr, 16);
        let trb = unsafe { read_volatile(addr as *const Trb) };
        if trb.control & CYCLE != self.event_cycle {
            return None;
        }
        self.event_next += 1;
        if self.event_next == RING_TRBS {
            self.event_next = 0;
            self.event_cycle ^= 1;
        }
        let dequeue = self.events.phys as u64 + self.dma_offset + self.event_next as u64 * 16;
        wr64(self.rt + ERDP, dequeue | ERDP_BUSY);
        Some(trb)
    }

    /// Handles every event waiting. Returns the ones `want` picks out
    /// (instead of handling them).
    fn handle_events(&mut self, mut want: impl FnMut(&Trb) -> bool) -> Option<Trb> {
        while let Some(ev) = self.next_event() {
            if want(&ev) {
                return Some(ev);
            }
            match ev.kind() {
                TRB_PORT_CHANGE => {
                    let port = (ev.param >> 24) as u8;
                    if port >= 1 && port <= self.ports {
                        self.changed |= 1 << (port - 1);
                    }
                }
                TRB_TRANSFER_EVENT => self.transfer_done(&ev),
                TRB_COMMAND_DONE => log::debug!("{}: stray command completion {:?}", self.name, ev),
                k => log::debug!("{}: event type {}", self.name, k),
            }
        }
        None
    }

    /// Waits up to `ms` for the event `want` picks out, handling others.
    fn wait_event(&mut self, ms: u64, mut want: impl FnMut(&Trb) -> bool) -> Option<Trb> {
        let deadline = timer::deadline_after_ms(ms);
        loop {
            if let Some(ev) = self.handle_events(&mut want) {
                return Some(ev);
            }
            if timer::passed(deadline) {
                return None;
            }
            core::hint::spin_loop();
        }
    }

    /// Runs a command; Ok(slot id from the completion) on success.
    fn command(&mut self, trb: Trb) -> Result<u8, u32> {
        let addr = self.commands.push(trb, self.dma_offset);
        self.ring_doorbell(0, 0);
        match self.wait_event(1000, |ev| ev.kind() == TRB_COMMAND_DONE && ev.param == addr) {
            Some(ev) if ev.code() == CC_SUCCESS => Ok(ev.slot()),
            Some(ev) => Err(ev.code()),
            None => Err(0),
        }
    }

    // ---- ports and devices ----------------------------------------------------------

    /// Called often by the USB task: handles events, looks at ports that
    /// changed, and repeats held keys.
    pub fn poll(&mut self) {
        self.handle_events(|_| false);
        while self.changed != 0 {
            let port = self.changed.trailing_zeros() as u8 + 1;
            self.changed &= !(1 << (port - 1));
            self.port_changed(port);
        }
        for d in &mut self.devices {
            for h in &mut d.hids {
                h.hid.tick();
            }
        }
    }

    fn port_changed(&mut self, port: u8) {
        self.clear_port_changes(port);
        let sc = self.portsc(port);
        let present = self.devices.iter().position(|d| d.port == port);
        if sc & PORT_CONNECTED == 0 {
            if let Some(i) = present {
                let d = self.devices.remove(i);
                log::info!("{}: port {}: unplugged", self.name, port);
                for h in &d.hids {
                    h.hid.unplugged();
                }
                let _ = self.command(Trb { param: 0, status: 0, control: TRB_DISABLE_SLOT << 10 | (d.slot as u32) << 24 });
                unsafe { write_volatile((self.dcbaa.virt() as *mut u64).add(d.slot as usize), 0) };
                dma::clean(self.dcbaa.virt() + 8 * d.slot as usize, 8);
            }
            return;
        }
        if present.is_some() {
            return;
        }
        // USB 2 ports need a reset to be enabled; USB 3 ones enable
        // themselves.
        if sc & PORT_ENABLED == 0 {
            self.write_portsc(port, sc | PORT_RESET);
            if !wait(500, || self.portsc(port) & PORT_RESET_CHANGE != 0) {
                log::warn!("{}: port {}: reset didn't finish (PORTSC {:#x})", self.name, port, self.portsc(port));
                return;
            }
            self.clear_port_changes(port);
            // Recovery time after a reset (USB 2: 10 ms).
            timer::spin_ms(20);
        }
        let sc = self.portsc(port);
        if sc & PORT_ENABLED == 0 {
            log::warn!("{}: port {}: connected but not enabled (PORTSC {:#x})", self.name, port, sc);
            return;
        }
        let speed = (sc >> 10) & 0xf;
        match self.attach(port, speed) {
            Ok(()) => {}
            Err(why) => log::warn!("{}: port {}: {}", self.name, port, why),
        }
    }

    fn input_ctx(&self, d: &Device, index: usize) -> *mut u32 {
        (d.input.virt() + index * self.ctx) as *mut u32
    }

    /// Sets up a new device on `port`: slot, address, descriptors, and its
    /// HID interfaces.
    fn attach(&mut self, port: u8, speed: u32) -> Result<(), &'static str> {
        let slot = self.command(Trb { param: 0, status: 0, control: TRB_ENABLE_SLOT << 10 }).map_err(|_| "no free slot")?;
        let dma = self.dma_offset;
        let mut d = Device {
            slot, port, speed,
            input: Page::new().ok_or("out of memory")?,
            output: Page::new().ok_or("out of memory")?,
            ep0: Ring::new(dma).ok_or("out of memory")?,
            buf: Page::new().ok_or("out of memory")?,
            hids: Vec::new(),
        };
        unsafe { write_volatile((self.dcbaa.virt() as *mut u64).add(slot as usize), d.output.phys as u64 + dma) };
        dma::clean(self.dcbaa.virt() + 8 * slot as usize, 8);

        let mps0: u32 = match speed {
            4.. => 512,
            3 => 64,
            _ => 8,
        };
        unsafe {
            let icc = self.input_ctx(&d, 0);
            write_volatile(icc.add(1), 0b11); // add the slot and EP0
            let sl = self.input_ctx(&d, 1);
            write_volatile(sl, 1 << 27 | speed << 20);
            write_volatile(sl.add(1), (port as u32) << 16);
            let ep0 = self.input_ctx(&d, 2);
            write_volatile(ep0.add(1), mps0 << 16 | 4 << 3 | 3 << 1); // control, 3 retries
            let deq = d.ep0.start(dma) | 1;
            write_volatile(ep0.add(2), deq as u32);
            write_volatile(ep0.add(3), (deq >> 32) as u32);
            write_volatile(ep0.add(4), 8);
        }
        dma::clean(d.input.virt(), 4096);
        let input_addr = d.input.phys as u64 + dma;
        if let Err(code) = self.command(Trb { param: input_addr, status: 0, control: TRB_ADDRESS_DEVICE << 10 | (slot as u32) << 24 }) {
            log::warn!("{}: port {}: address device failed (code {})", self.name, port, code);
            let _ = self.command(Trb { param: 0, status: 0, control: TRB_DISABLE_SLOT << 10 | (slot as u32) << 24 });
            return Err("couldn't address the device");
        }

        // The first 8 bytes of the device descriptor say EP0's real packet size.
        let head = self.control_in(&mut d, 0x80, 6, 0x0100, 0, 8)?;
        let real_mps0 = if speed >= 4 { 1u32 << head[7].min(9) } else { head[7] as u32 };
        if real_mps0 != mps0 && real_mps0 != 0 {
            unsafe {
                write_volatile(self.input_ctx(&d, 0).add(1), 0b10);
                let ep0 = self.input_ctx(&d, 2);
                write_volatile(ep0.add(1), real_mps0 << 16 | 4 << 3 | 3 << 1);
            }
            dma::clean(d.input.virt(), 4096);
            self.command(Trb { param: input_addr, status: 0, control: TRB_EVALUATE_CONTEXT << 10 | (slot as u32) << 24 })
                .map_err(|_| "couldn't set EP0's packet size")?;
        }
        let desc = self.control_in(&mut d, 0x80, 6, 0x0100, 0, 18)?;
        let (vendor, product) = (u16::from_le_bytes([desc[8], desc[9]]), u16::from_le_bytes([desc[10], desc[11]]));
        if desc[4] == 9 {
            log::warn!("{}: port {}: a hub ({:04x}:{:04x}); hubs aren't supported yet, so plug keyboards and mice straight in",
                self.name, port, vendor, product);
        }
        let head = self.control_in(&mut d, 0x80, 6, 0x0200, 0, 9)?;
        let total = (u16::from_le_bytes([head[2], head[3]]) as usize).min(4096);
        let config_value = head[5];
        let config = self.control_in(&mut d, 0x80, 6, 0x0200, 0, total)?;
        let interfaces = hid_interfaces(&config);
        log::info!("{}: port {}: device {:04x}:{:04x}, speed {}, {} HID boot interface(s)",
            self.name, port, vendor, product, speed, interfaces.len());

        self.control_out(&mut d, 0x00, 9, config_value as u16, 0)?; // SET_CONFIGURATION
        if !interfaces.is_empty() {
            self.configure_hids(&mut d, &interfaces)?;
        }
        self.devices.push(d);
        Ok(())
    }

    /// Configures each HID interface's interrupt endpoint and starts
    /// reading reports from it.
    fn configure_hids(&mut self, d: &mut Device, interfaces: &[HidInterface]) -> Result<(), &'static str> {
        let dma = self.dma_offset;
        // Copy the slot context the controller keeps into the input context.
        dma::invalidate(d.output.virt(), 4096);
        let mut add = 1u32; // the slot context
        let mut last_dci = 1;
        for i in interfaces {
            let dci = (i.endpoint & 0xf) * 2 + 1;
            let ring = Ring::new(dma).ok_or("out of memory")?;
            // xHCI intervals are 2^n * 125 µs; full and low speed
            // descriptors count in ms, faster ones are already 2^(n-1).
            let interval = if d.speed >= 3 {
                (i.interval.clamp(1, 16) - 1) as u32
            } else {
                (31 - ((i.interval.max(1) as u32) * 8).leading_zeros()).clamp(3, 10)
            };
            unsafe {
                let ep = self.input_ctx(d, 1 + dci as usize);
                for w in 0..(self.ctx / 4) {
                    write_volatile(ep.add(w), 0);
                }
                write_volatile(ep, interval << 16);
                write_volatile(ep.add(1), (i.max_packet as u32) << 16 | 7 << 3 | 3 << 1); // interrupt IN
                let deq = ring.start(dma) | 1;
                write_volatile(ep.add(2), deq as u32);
                write_volatile(ep.add(3), (deq >> 32) as u32);
                write_volatile(ep.add(4), (i.max_packet as u32) << 16 | i.max_packet as u32);
            }
            add |= 1 << dci;
            last_dci = last_dci.max(dci as u32);
            let hid = Hid::new(i.protocol);
            d.hids.push(HidEndpoint { dci, max_packet: i.max_packet, ring, buf: Page::new().ok_or("out of memory")?, hid });
        }
        unsafe {
            let icc = self.input_ctx(d, 0);
            write_volatile(icc, 0);
            write_volatile(icc.add(1), add);
            let sl = self.input_ctx(d, 1);
            let out = d.output.virt() as *const u32;
            for w in 0..(self.ctx / 4) {
                write_volatile(sl.add(w), read_volatile(out.add(w)));
            }
            let w0 = read_volatile(sl) & !(0x1f << 27);
            write_volatile(sl, w0 | last_dci << 27);
            write_volatile(sl.add(3), 0); // slot state etc. are the controller's
        }
        dma::clean(d.input.virt(), 4096);
        let input_addr = d.input.phys as u64 + dma;
        self.command(Trb { param: input_addr, status: 0, control: TRB_CONFIGURE_EP << 10 | (d.slot as u32) << 24 })
            .map_err(|_| "couldn't configure the HID endpoints")?;

        for i in interfaces {
            // Boot protocol, so reports have the fixed layout.
            self.control_out(d, 0x21, 0x0b, 0, i.interface as u16)?; // SET_PROTOCOL(boot)
            if i.protocol == hid::KEYBOARD {
                // Only report changes (the keyboard doesn't repeat); some
                // keyboards refuse, which is fine.
                let _ = self.control_out(d, 0x21, 0x0a, 0, i.interface as u16); // SET_IDLE(0)
            }
        }
        for h in 0..d.hids.len() {
            self.queue_report(d, h);
        }
        Ok(())
    }

    /// Queues a read of the next report from HID endpoint `h` of `d`.
    fn queue_report(&self, d: &mut Device, h: usize) {
        let dma = self.dma_offset;
        let e = &mut d.hids[h];
        dma::invalidate(e.buf.virt(), e.max_packet as usize);
        let param = e.buf.phys as u64 + dma;
        e.ring.push(Trb { param, status: e.max_packet as u32, control: TRB_NORMAL << 10 | IOC | ISP }, dma);
        self.ring_doorbell(d.slot, e.dci);
    }

    /// A transfer finished: if it's a HID report, hands it over and asks
    /// for the next one.
    fn transfer_done(&mut self, ev: &Trb) {
        let slot = ev.slot();
        let dci = ((ev.control >> 16) & 0x1f) as u8;
        let Some(di) = self.devices.iter().position(|d| d.slot == slot) else { return };
        let mut d = self.devices.swap_remove(di);
        if let Some(h) = d.hids.iter().position(|h| h.dci == dci) {
            let e = &mut d.hids[h];
            if ev.code() == CC_SUCCESS || ev.code() == CC_SHORT_PACKET {
                let len = (e.max_packet as usize).saturating_sub((ev.status & 0xff_ffff) as usize);
                dma::invalidate(e.buf.virt(), len);
                let report = unsafe { core::slice::from_raw_parts(e.buf.virt() as *const u8, len) };
                e.hid.report(report);
                self.queue_report(&mut d, h);
            } else {
                // A stalled or failed endpoint stays stopped; unplugging
                // and replugging starts it again.
                log::warn!("{}: slot {} endpoint {}: transfer failed (code {})", self.name, slot, dci, ev.code());
            }
        }
        self.devices.push(d);
    }

    // ---- control transfers ------------------------------------------------------------

    /// A control transfer with `len` bytes of data in; returns them.
    fn control_in(&mut self, d: &mut Device, request_type: u8, request: u8, value: u16, index: u16, len: usize) -> Result<Vec<u8>, &'static str> {
        let n = self.control(d, request_type, request, value, index, len)?;
        dma::invalidate(d.buf.virt(), len);
        let data = unsafe { core::slice::from_raw_parts(d.buf.virt() as *const u8, n) };
        if n < len.min(2) {
            return Err("short descriptor");
        }
        let mut v = data.to_vec();
        v.resize(len, 0);
        Ok(v)
    }

    /// A control transfer with no data.
    fn control_out(&mut self, d: &mut Device, request_type: u8, request: u8, value: u16, index: u16) -> Result<(), &'static str> {
        self.control(d, request_type, request, value, index, 0).map(|_| ())
    }

    /// Runs a control transfer on EP0 (data, if any, in, into `d.buf`);
    /// returns how many bytes came.
    fn control(&mut self, d: &mut Device, request_type: u8, request: u8, value: u16, index: u16, len: usize) -> Result<usize, &'static str> {
        let dma = self.dma_offset;
        let setup = request_type as u64 | (request as u64) << 8 | (value as u64) << 16 | (index as u64) << 32 | (len as u64) << 48;
        let has_data = len > 0;
        let trt = if has_data { 3 << 16 } else { 0 }; // IN data stage, or none
        d.ep0.push(Trb { param: setup, status: 8, control: TRB_SETUP << 10 | IDT | trt }, dma);
        let mut data_addr = 0;
        if has_data {
            dma::invalidate(d.buf.virt(), len);
            data_addr = d.ep0.push(Trb { param: d.buf.phys as u64 + dma, status: len as u32, control: TRB_DATA << 10 | DIR_IN | ISP | IOC }, dma);
        }
        // Status stage: the other direction from the data (IN if none).
        let status_dir = if has_data { 0 } else { DIR_IN };
        let status_addr = d.ep0.push(Trb { param: 0, status: 0, control: TRB_STATUS << 10 | IOC | status_dir }, dma);
        self.ring_doorbell(d.slot, 1);
        let slot = d.slot;
        let mut got = len;
        loop {
            let ev = self.wait_event(1000, |ev| ev.kind() == TRB_TRANSFER_EVENT && ev.slot() == slot && (ev.control >> 16) & 0x1f == 1)
                .ok_or("the device didn't answer")?;
            match ev.code() {
                CC_SUCCESS | CC_SHORT_PACKET => {}
                6 => return Err("the device stalled the request"),
                _ => return Err("control transfer failed"),
            }
            if ev.param == data_addr && has_data {
                got = len.saturating_sub((ev.status & 0xff_ffff) as usize);
            }
            if ev.param == status_addr {
                return Ok(got);
            }
        }
    }
}

/// Finds the HID boot keyboard and mouse interfaces in a configuration
/// descriptor, with their interrupt IN endpoints.
fn hid_interfaces(config: &[u8]) -> Vec<HidInterface> {
    let mut out = Vec::new();
    let mut current: Option<(u8, u8)> = None; // (interface, protocol) of a HID boot interface
    let mut i = 0;
    while i + 2 <= config.len() {
        let len = config[i] as usize;
        if len < 2 || i + len > config.len() {
            break;
        }
        let d = &config[i..i + len];
        match d[1] {
            4 if len >= 9 => {
                // Interface: class 3 (HID), subclass 1 (boot).
                current = (d[5] == 3 && d[6] == 1 && (d[7] == hid::KEYBOARD || d[7] == hid::MOUSE)).then_some((d[2], d[7]));
            }
            5 if len >= 7 => {
                // Endpoint: interrupt (attributes 3) IN (address bit 7).
                if let Some((interface, protocol)) = current {
                    if d[2] & 0x80 != 0 && d[3] & 3 == 3 {
                        let max_packet = u16::from_le_bytes([d[4], d[5]]) & 0x7ff;
                        out.push(HidInterface { interface, protocol, endpoint: d[2], max_packet: max_packet.max(1), interval: d[6] });
                        current = None;
                    }
                }
            }
            _ => {}
        }
        i += len;
    }
    out
}
