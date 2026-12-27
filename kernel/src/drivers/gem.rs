//! The Pi 5's Ethernet: RP1's Cadence GEM MAC (Linux's macb driver,
//! "raspberrypi,rp1-gem") with a Broadcom BCM54213PE PHY on MDIO address
//! 1, wired RGMII with the PHY adding both clock delays ("rgmii-id").
//!
//! Polled: RP1's interrupts reach the GIC only through PCIe MSI-X, so the
//! net task looks at the rings every couple of milliseconds instead.
//!
//! RP1 is behind PCIe and doesn't snoop the CPU's caches, and the rings'
//! 16-byte descriptors share 64-byte cache lines. Writing a descriptor
//! back to RAM (`dma::clean`) writes its whole line, which would undo
//! anything the MAC just wrote to a neighbour. So the CPU only ever writes
//! a line none of whose descriptors the MAC owns: received descriptors go
//! back to the MAC a line at a time, and a frame is only queued in a line
//! once the frames before it in that line are sent.

use core::ptr::{read_volatile, write_volatile};
use smoltcp::phy::{self, Device, DeviceCapabilities, Medium};
use smoltcp::time::Instant;
use crate::arch::timer;
use crate::drivers::{dma, rp1};
use crate::mm::frame;
use crate::mm::layout::{phys_to_virt, PAGE_SIZE};

const BASE: usize = rp1::BASE + 0x10_0000;

// ---- registers (Linux's macb.h, GEM layout) ---------------------------------------

const NCR: usize = 0x000;
const NCFGR: usize = 0x004;
const NSR: usize = 0x008;
const USRIO: usize = 0x00c;
const DMACFG: usize = 0x010;
const TSR: usize = 0x014;
const RBQP: usize = 0x018;
const TBQP: usize = 0x01c;
const RSR: usize = 0x020;
const ISR: usize = 0x024;
const IDR: usize = 0x02c;
const MAN: usize = 0x034;
const AMP: usize = 0x054;
const SA1B: usize = 0x088;
const SA1T: usize = 0x08c;
const MID: usize = 0x0fc;
const DCFG1: usize = 0x280;
const DCFG6: usize = 0x294;
/// Queues 1..: their own ring pointers and interrupt disables.
const TBQP_Q: usize = 0x440;
const RBQP_Q: usize = 0x480;
const IDR_Q: usize = 0x620;
const TBQPH: usize = 0x4c8;
const RBQPH: usize = 0x4d4;

const NCR_RE: u32 = 1 << 2;
const NCR_TE: u32 = 1 << 3;
const NCR_MPE: u32 = 1 << 4;
const NCR_CLRSTAT: u32 = 1 << 5;
const NCR_TSTART: u32 = 1 << 9;

const NCFGR_SPD: u32 = 1 << 0;
const NCFGR_FD: u32 = 1 << 1;
const NCFGR_GBE: u32 = 1 << 10;
const NCFGR_DRFCS: u32 = 1 << 17;
/// MDC = pclk (200 MHz) / 128: under MDIO's 2.5 MHz.
const NCFGR_CLK_DIV128: u32 = 6 << 18;
const NCFGR_DBW_SHIFT: u32 = 21;

const NSR_MDIO_IDLE: u32 = 1 << 2;

const DMACFG_BURST16: u32 = 16;
const DMACFG_RXBMS_FULL: u32 = 3 << 8;
const DMACFG_TXPBMS: u32 = 1 << 10;
const DMACFG_RXBS_SHIFT: u32 = 16;
const DMACFG_ADDR64: u32 = 1 << 30;

const DCFG6_DAW64: u32 = 1 << 23;

// Descriptors: 4 words with 64-bit addressing (address low, control,
// address high, unused).
const DESC: usize = 16;
const RX_USED: u32 = 1 << 0;
const RX_WRAP: u32 = 1 << 1;
const RX_LEN: u32 = 0x1fff;
const RX_SOF: u32 = 1 << 14;
const RX_EOF: u32 = 1 << 15;
const TX_LAST: u32 = 1 << 15;
const TX_WRAP: u32 = 1 << 30;
const TX_USED: u32 = 1 << 31;

const RING: usize = 128;
const BUF: usize = 2048;
const PER_LINE: usize = 64 / DESC;
const ETH_FRAME_LEN: usize = 1514;

// MII registers.
const BMCR: u8 = 0;
const BMSR: u8 = 1;
const PHYID1: u8 = 2;
const PHYID2: u8 = 3;
const ADVERTISE: u8 = 4;
const LPA: u8 = 5;
const CTRL1000: u8 = 9;
const STAT1000: u8 = 10;
const BMCR_RESET: u16 = 1 << 15;
const BMCR_ANENABLE: u16 = 1 << 12;
const BMCR_ANRESTART: u16 = 1 << 9;
const BMSR_LSTATUS: u16 = 1 << 2;
// Broadcom shadow registers (Linux's brcmphy.h).
const BCM_AUX_CTL: u8 = 0x18;
const BCM_AUXCTL_MISC: u16 = 0x07;
const BCM_AUXCTL_MISC_WREN: u16 = 0x8000;
const BCM_AUXCTL_RGMII_SKEW_EN: u16 = 0x0100;
const BCM_SHD: u8 = 0x1c;
const BCM_SHD_WRITE: u16 = 0x8000;
const BCM_SHD_CLK_CTL: u16 = 0x3;
const BCM_SHD_GTXCLK_EN: u16 = 1 << 9;

/// RP1 GPIO 32: the PHY's reset, active low.
const PHY_RESET_GPIO: u32 = 32;
const PHY_ID_BCM54213PE: u32 = 0x600d_84a2;

fn rd(off: usize) -> u32 {
    unsafe { read_volatile(phys_to_virt(BASE + off) as *const u32) }
}
fn wr(off: usize, v: u32) {
    unsafe { write_volatile(phys_to_virt(BASE + off) as *mut u32, v) }
}

// ---- MDIO -------------------------------------------------------------------------

fn mdio_wait() -> bool {
    let deadline = timer::deadline_after_ms(10);
    while rd(NSR) & NSR_MDIO_IDLE == 0 {
        if timer::passed(deadline) {
            return false;
        }
        core::hint::spin_loop();
    }
    true
}

/// Clause 22 read; 0xffff if the bus doesn't answer.
fn mdio_read(phy: u8, reg: u8) -> u16 {
    if !mdio_wait() {
        return 0xffff;
    }
    wr(MAN, 1 << 30 | 2 << 28 | (phy as u32) << 23 | (reg as u32) << 18 | 2 << 16);
    if !mdio_wait() {
        return 0xffff;
    }
    rd(MAN) as u16
}

fn mdio_write(phy: u8, reg: u8, val: u16) {
    if mdio_wait() {
        wr(MAN, 1 << 30 | 1 << 28 | (phy as u32) << 23 | (reg as u32) << 18 | 2 << 16 | val as u32);
        mdio_wait();
    }
}

fn phy_id(phy: u8) -> u32 {
    (mdio_read(phy, PHYID1) as u32) << 16 | mdio_read(phy, PHYID2) as u32
}

fn id_ok(id: u32) -> bool {
    id != 0 && id != 0xffff_ffff && id & 0xffff != 0xffff
}

/// Finds the PHY: at address 1 as the device tree says, after a reset
/// pulse if nothing answers, or anywhere on the bus.
fn find_phy() -> Option<(u8, u32)> {
    let id = phy_id(1);
    if id_ok(id) {
        return Some((1, id));
    }
    log::info!("eth0: no PHY answers at MDIO address 1 ({:#x}); pulsing its reset (GPIO {})", id, PHY_RESET_GPIO);
    rp1::gpio_output(PHY_RESET_GPIO, false);
    timer::delay_ms(5);
    rp1::gpio_set(PHY_RESET_GPIO, true);
    timer::delay_ms(50);
    (0..32u8).map(|a| (a, phy_id(a))).find(|&(_, id)| id_ok(id))
}

/// Resets the PHY, sets its RGMII clock delays the way Linux's broadcom
/// driver does for "rgmii-id", and starts autonegotiation.
fn setup_phy(phy: u8, id: u32) {
    mdio_write(phy, BMCR, BMCR_RESET);
    let deadline = timer::deadline_after_ms(500);
    while mdio_read(phy, BMCR) & BMCR_RESET != 0 && !timer::passed(deadline) {
        timer::delay_ms(1);
    }
    if id & 0xffff_fff0 == PHY_ID_BCM54213PE & 0xffff_fff0 {
        // RX delay: the MISC shadow of AUX_CTL, RGMII_SKEW_EN.
        mdio_write(phy, BCM_AUX_CTL, 0x7 | BCM_AUXCTL_MISC << 12);
        let misc = mdio_read(phy, BCM_AUX_CTL) | BCM_AUXCTL_MISC_WREN | BCM_AUXCTL_RGMII_SKEW_EN;
        mdio_write(phy, BCM_AUX_CTL, BCM_AUXCTL_MISC | misc);
        // TX delay: shadow 0x1c/0x03, GTXCLK_EN.
        mdio_write(phy, BCM_SHD, BCM_SHD_CLK_CTL << 10);
        let clk = mdio_read(phy, BCM_SHD) & 0x3ff | BCM_SHD_GTXCLK_EN;
        mdio_write(phy, BCM_SHD, BCM_SHD_WRITE | BCM_SHD_CLK_CTL << 10 | clk);
    } else {
        log::warn!("eth0: PHY {:#x} isn't the expected BCM54213PE; leaving its RGMII delays alone", id);
    }
    // Everything 10/100/1000, then restart autonegotiation.
    mdio_write(phy, ADVERTISE, 0x01e1);
    mdio_write(phy, CTRL1000, 0x0300);
    mdio_write(phy, BMCR, BMCR_ANENABLE | BMCR_ANRESTART);
}

// ---- memory the MAC uses -------------------------------------------------------------

/// Physically contiguous pages.
struct Region {
    phys: usize,
    pages: usize,
}

impl Region {
    fn new(bytes: usize) -> Option<Self> {
        let pages = bytes.div_ceil(PAGE_SIZE);
        let phys = frame::alloc_contiguous(pages)?;
        let r = Region { phys, pages };
        unsafe { core::ptr::write_bytes(r.virt() as *mut u8, 0, pages * PAGE_SIZE) };
        dma::clean(r.virt(), pages * PAGE_SIZE);
        Some(r)
    }
    fn virt(&self) -> usize {
        phys_to_virt(self.phys)
    }
}

impl Drop for Region {
    fn drop(&mut self) {
        for p in 0..self.pages {
            frame::free(self.phys + p * PAGE_SIZE);
        }
    }
}

/// A ring of descriptors and the buffer each points at.
struct Ring {
    descs: Region,
    bufs: Region,
    /// What to add to a physical address for the MAC.
    dma_offset: u64,
}

impl Ring {
    fn new(dma_offset: u64) -> Option<Self> {
        Some(Ring { descs: Region::new(RING * DESC)?, bufs: Region::new(RING * BUF)?, dma_offset })
    }
    fn desc(&self, i: usize) -> *mut u32 {
        (self.descs.virt() + i * DESC) as *mut u32
    }
    fn buf(&self, i: usize) -> usize {
        self.bufs.virt() + i * BUF
    }
    fn buf_dma(&self, i: usize) -> u64 {
        (self.bufs.phys + i * BUF) as u64 + self.dma_offset
    }
    fn base_dma(&self) -> u64 {
        self.descs.phys as u64 + self.dma_offset
    }
    /// Word 1 (control/status) of descriptor i, fresh from RAM.
    fn status(&self, i: usize) -> u32 {
        dma::invalidate(self.desc(i) as usize, DESC);
        unsafe { read_volatile(self.desc(i).add(1)) }
    }
    /// Writes descriptor i (the high address word first: the low word's
    /// bit 0 is RX's ownership bit). Not written back to RAM yet.
    fn set(&self, i: usize, addr: u64, ctrl: u32, low_bits: u32) {
        unsafe {
            write_volatile(self.desc(i).add(2), (addr >> 32) as u32);
            write_volatile(self.desc(i).add(3), 0);
            write_volatile(self.desc(i).add(1), ctrl);
            write_volatile(self.desc(i), addr as u32 | low_bits);
        }
    }
    /// Writes back the cache line holding descriptors `first..first + PER_LINE`.
    fn flush_line(&self, first: usize) {
        dma::clean(self.desc(first) as usize, PER_LINE * DESC);
    }
}

// ---- the device -------------------------------------------------------------------

/// Receive side: the MAC owns every descriptor except the ones in the
/// line `next` is in that the CPU has taken (`next % PER_LINE` of them).
struct Rx {
    ring: Ring,
    next: usize,
}

impl Rx {
    /// Gives descriptor i to the MAC (the caller writes back its line).
    fn give(&self, i: usize) {
        let wrap = if i == RING - 1 { RX_WRAP } else { 0 };
        self.ring.set(i, self.ring.buf_dma(i), 0, wrap);
    }
    /// The frame in descriptor `next`, if the MAC has filled it: its length.
    fn ready(&self) -> Option<u32> {
        dma::invalidate(self.ring.desc(self.next) as usize, DESC);
        let w0 = unsafe { read_volatile(self.ring.desc(self.next)) };
        (w0 & RX_USED != 0).then(|| unsafe { read_volatile(self.ring.desc(self.next).add(1)) })
    }
    /// Done with descriptor `next`; once a whole line is done, hands it back.
    fn advance(&mut self) {
        self.next = (self.next + 1) % RING;
        if self.next % PER_LINE == 0 {
            let first = (self.next + RING - PER_LINE) % RING;
            for i in first..first + PER_LINE {
                self.give(i);
            }
            self.ring.flush_line(first);
        }
    }
}

/// Transmit side: descriptors `tail..head` are the MAC's, the rest the CPU's.
struct Tx {
    ring: Ring,
    head: usize,
    tail: usize,
}

impl Tx {
    fn in_flight(&self) -> usize {
        (self.head + RING - self.tail) % RING
    }
    /// Takes back the descriptors the MAC has sent.
    fn reclaim(&mut self) {
        while self.tail != self.head && self.ring.status(self.tail) & TX_USED != 0 {
            self.tail = (self.tail + 1) % RING;
        }
    }
    /// Whether descriptor `head` may be written: nothing in its line is
    /// the MAC's. If only frames already queued in its line are in the
    /// way, waits (briefly) for them to go.
    fn head_free(&mut self) -> bool {
        self.reclaim();
        if self.in_flight() >= RING - PER_LINE {
            return false;
        }
        let deadline = timer::deadline_after_ms(5);
        while self.tail != self.head && self.tail / PER_LINE == self.head / PER_LINE {
            if timer::passed(deadline) {
                return false;
            }
            self.reclaim();
        }
        true
    }
}

pub struct Gem {
    mac: [u8; 6],
    rx: Rx,
    tx: Tx,
    /// Queues 1..'s rings: one descriptor the MAC never owns.
    _dummy: Region,
    phy: u8,
    link: Option<(u32, bool)>,
    /// When the PHY is next asked about the link.
    next_link_check: u64,
    /// The last link state reported through `link_changed`.
    reported: Option<bool>,
}

impl Gem {
    pub fn init() -> Option<Self> {
        // pclk/hclk are RP1's system clock, always running; the MAC's
        // RGMII transmit clock and its timestamp unit's might not be.
        rp1::clock_on("eth", 0x64, 0, 1);
        rp1::clock_on("eth_tsu", 0x134, 0, 1);

        let mid = rd(MID);
        if mid == 0 || mid == 0xffff_ffff {
            log::warn!("eth0: no GEM at {:#x} (MID {:#x})", BASE, mid);
            return None;
        }
        let (dcfg1, dcfg6) = (rd(DCFG1), rd(DCFG6));
        log::info!("eth0: GEM MID {:#x}, DCFG1 {:#x}, DCFG6 {:#x}", mid, dcfg1, dcfg6);
        if dcfg6 & DCFG6_DAW64 == 0 {
            log::warn!("eth0: GEM without 64-bit DMA; RP1 can't reach KOS's RAM with 32-bit addresses");
            return None;
        }
        let dbw = match dcfg1 >> 25 & 7 {
            1 => 0,
            2 => 1,
            _ => 2,
        };

        // Stop everything, clear the counters and any pending status.
        wr(NCR, 0);
        wr(NCR, NCR_CLRSTAT);
        wr(TSR, 0xffff_ffff);
        wr(RSR, 0xffff_ffff);
        wr(IDR, 0xffff_ffff);
        let queues = dcfg6 & 0xfffe;
        for q in 1..16 {
            if queues & 1 << q != 0 {
                wr(IDR_Q + 4 * (q - 1), 0xffff_ffff);
            }
        }
        let _ = rd(ISR);
        wr(ISR, 0xffff_ffff);

        // Full duplex gigabit until the PHY says otherwise.
        wr(NCFGR, NCFGR_CLK_DIV128 | dbw << NCFGR_DBW_SHIFT | NCFGR_DRFCS | NCFGR_FD | NCFGR_GBE);
        wr(NCR, NCR_MPE);

        let Some((phy, id)) = find_phy() else {
            log::warn!("eth0: no PHY answers on MDIO");
            return None;
        };
        log::info!("eth0: PHY at MDIO address {}, id {:#x}", phy, id);
        setup_phy(phy, id);

        let mac = crate::drivers::mailbox::board_mac().unwrap_or_else(|| {
            let r = crate::rand::u64().to_le_bytes();
            log::warn!("eth0: the firmware gave no MAC address; making one up");
            [0x02, r[0], r[1], r[2], r[3], r[4]]
        });

        let offset = *rp1::dma_offsets().first()?;
        let rx = Rx { ring: Ring::new(offset)?, next: 0 };
        let tx = Tx { ring: Ring::new(offset)?, head: 0, tail: 0 };

        // Queues other than 0 get a ring of one descriptor that's never
        // theirs, as Linux does: "used" read as either an RX or a TX one.
        let dummy = Region::new(DESC)?;
        let dummy_dma = dummy.phys as u64 + offset;
        unsafe {
            let d = dummy.virt() as *mut u32;
            write_volatile(d, dummy_dma as u32 | RX_USED | RX_WRAP);
            write_volatile(d.add(1), TX_USED | TX_WRAP);
            write_volatile(d.add(2), (dummy_dma >> 32) as u32);
        }
        dma::clean(dummy.virt(), DESC);
        for q in 1..16 {
            if queues & 1 << q != 0 {
                wr(TBQP_Q + 4 * (q - 1), dummy_dma as u32);
                wr(RBQP_Q + 4 * (q - 1), dummy_dma as u32);
            }
        }

        wr(DMACFG, DMACFG_BURST16 | DMACFG_RXBMS_FULL | DMACFG_TXPBMS | ((BUF / 64) as u32) << DMACFG_RXBS_SHIFT | DMACFG_ADDR64);
        // AXI pipelining, from the device tree's cdns,ar2r/aw2w-max-pipe
        // and cdns,use-aw2b-fill.
        wr(AMP, 8 | 8 << 8 | 1 << 16);
        wr(USRIO, 1); // RGMII
        wr(SA1B, u32::from_le_bytes([mac[0], mac[1], mac[2], mac[3]]));
        wr(SA1T, u16::from_le_bytes([mac[4], mac[5]]) as u32);
        let mut gem = Gem { mac, rx, tx, _dummy: dummy, phy, link: None, next_link_check: 0, reported: None };
        gem.reset_rings();
        log::info!("eth0: mac {:02x?}, rings at DMA {:#x} / {:#x}, DMACFG {:#x}",
            mac, gem.rx.ring.base_dma(), gem.tx.ring.base_dma(), rd(DMACFG));
        Some(gem)
    }

    /// Gives every receive descriptor to the MAC, takes every transmit one
    /// back, and points the MAC at the start of both rings. Turning the
    /// receiver and transmitter off (link down) sends the MAC back to the
    /// start too, so this runs again whenever the link comes up.
    fn reset_rings(&mut self) {
        for i in 0..RING {
            self.rx.give(i);
            self.tx.ring.set(i, self.tx.ring.buf_dma(i), TX_USED | if i == RING - 1 { TX_WRAP } else { 0 }, 0);
        }
        dma::clean(self.rx.ring.descs.virt(), RING * DESC);
        dma::clean(self.tx.ring.descs.virt(), RING * DESC);
        dma::invalidate(self.rx.ring.bufs.virt(), RING * BUF);
        self.rx.next = 0;
        self.tx.head = 0;
        self.tx.tail = 0;
        wr(RBQPH, (self.rx.ring.base_dma() >> 32) as u32);
        wr(RBQP, self.rx.ring.base_dma() as u32);
        wr(TBQPH, (self.tx.ring.base_dma() >> 32) as u32);
        wr(TBQP, self.tx.ring.base_dma() as u32);
    }

    pub fn mac_address(&self) -> [u8; 6] {
        self.mac
    }

    /// Asks the PHY about the link (at most once a second), and when it
    /// changes, sets the MAC to match. Returns the link state when it
    /// differs from the last one returned.
    pub fn link_changed(&mut self) -> Option<bool> {
        if !timer::passed(self.next_link_check) {
            return None;
        }
        self.next_link_check = timer::deadline_after_ms(1000);
        // BMSR's link bit latches low: the second read is now.
        mdio_read(self.phy, BMSR);
        let up = mdio_read(self.phy, BMSR) & BMSR_LSTATUS != 0;
        let link = up.then(|| self.negotiated());
        if link != self.link {
            self.link = link;
            let ncfgr = rd(NCFGR) & !(NCFGR_SPD | NCFGR_FD | NCFGR_GBE);
            match link {
                Some((speed, full)) => {
                    let bits = match speed {
                        1000 => NCFGR_GBE,
                        100 => NCFGR_SPD,
                        _ => 0,
                    } | if full { NCFGR_FD } else { 0 };
                    wr(NCFGR, ncfgr | bits);
                    self.reset_rings();
                    wr(NCR, NCR_MPE | NCR_RE | NCR_TE);
                    log::info!("eth0: link up, {} Mb/s {}", speed, if full { "full duplex" } else { "half duplex" });
                }
                None => {
                    wr(NCR, NCR_MPE);
                    log::info!("eth0: link down");
                }
            }
        }
        if self.reported != Some(up) {
            self.reported = Some(up);
            return Some(up);
        }
        None
    }

    /// The speed and duplex autonegotiation settled on.
    fn negotiated(&self) -> (u32, bool) {
        let gig = mdio_read(self.phy, CTRL1000) & (mdio_read(self.phy, STAT1000) >> 2);
        if gig & 0x200 != 0 {
            return (1000, true);
        }
        if gig & 0x100 != 0 {
            return (1000, false);
        }
        let common = mdio_read(self.phy, ADVERTISE) & mdio_read(self.phy, LPA);
        if common & 0x100 != 0 {
            (100, true)
        } else if common & 0x80 != 0 {
            (100, false)
        } else {
            (10, common & 0x40 != 0)
        }
    }

    /// For the `net` command: the MAC's view of the rings.
    pub fn debug_state(&self) -> (u32, u32, usize, usize, usize) {
        (rd(TSR), rd(RSR), self.rx.next, self.tx.tail, self.tx.head)
    }
}

// ---- smoltcp -----------------------------------------------------------------------

pub struct RxToken<'a> {
    rx: &'a mut Rx,
    len: usize,
}

impl phy::RxToken for RxToken<'_> {
    fn consume<R, F: FnOnce(&[u8]) -> R>(self, f: F) -> R {
        let buf = self.rx.ring.buf(self.rx.next);
        dma::invalidate(buf, self.len);
        crate::stats::inc(&crate::stats::NET_RX_PACKETS);
        crate::stats::add(&crate::stats::NET_RX_BYTES, self.len as u64);
        f(unsafe { core::slice::from_raw_parts(buf as *const u8, self.len) })
        // Drop moves on to the next descriptor.
    }
}

impl Drop for RxToken<'_> {
    fn drop(&mut self) {
        self.rx.advance();
    }
}

pub struct TxToken<'a> {
    tx: &'a mut Tx,
}

impl phy::TxToken for TxToken<'_> {
    fn consume<R, F: FnOnce(&mut [u8]) -> R>(self, len: usize, f: F) -> R {
        let tx = self.tx;
        if len > BUF || !tx.head_free() {
            log::debug!("eth0: dropping a {} byte frame (ring busy or frame too big)", len);
            let mut scratch = alloc::vec![0u8; len];
            return f(&mut scratch);
        }
        let i = tx.head;
        let buf = tx.ring.buf(i);
        let result = f(unsafe { core::slice::from_raw_parts_mut(buf as *mut u8, len) });
        dma::clean(buf, len);
        let wrap = if i == RING - 1 { TX_WRAP } else { 0 };
        // Every other descriptor in this line is the CPU's, so writing the
        // line back is safe. Each frame is one buffer: LAST, length.
        tx.ring.set(i, tx.ring.buf_dma(i), len as u32 | TX_LAST | wrap, 0);
        tx.ring.flush_line(i - i % PER_LINE);
        tx.head = (i + 1) % RING;
        wr(NCR, rd(NCR) | NCR_TSTART);
        crate::stats::inc(&crate::stats::NET_TX_PACKETS);
        crate::stats::add(&crate::stats::NET_TX_BYTES, len as u64);
        result
    }
}

impl Device for Gem {
    type RxToken<'a> = RxToken<'a> where Self: 'a;
    type TxToken<'a> = TxToken<'a> where Self: 'a;

    fn receive(&mut self, _timestamp: Instant) -> Option<(Self::RxToken<'_>, Self::TxToken<'_>)> {
        loop {
            let status = self.rx.ready()?;
            let len = (status & RX_LEN) as usize;
            if status & (RX_SOF | RX_EOF) == RX_SOF | RX_EOF && len <= BUF {
                return Some((RxToken { rx: &mut self.rx, len }, TxToken { tx: &mut self.tx }));
            }
            // A frame spread over several buffers (too big for us), or a
            // piece of one: skip it.
            log::debug!("eth0: skipping rx descriptor {} (status {:#x})", self.rx.next, status);
            self.rx.advance();
        }
    }

    fn transmit(&mut self, _timestamp: Instant) -> Option<Self::TxToken<'_>> {
        self.tx.reclaim();
        if self.tx.in_flight() >= RING - PER_LINE {
            return None;
        }
        Some(TxToken { tx: &mut self.tx })
    }

    fn capabilities(&self) -> DeviceCapabilities {
        let mut caps = DeviceCapabilities::default();
        caps.max_transmission_unit = ETH_FRAME_LEN;
        caps.max_burst_size = Some(RING / 2);
        caps.medium = Medium::Ethernet;
        caps
    }
}
