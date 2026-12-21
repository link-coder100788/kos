//! The Raspberry Pi 5's SD card slot: a standard SD host controller
//! (SDHCI), driven one 512-byte sector at a time through its data port
//! (no DMA), polling instead of using interrupts.
//!
//! The firmware booted from this card, so the card is already powered,
//! clocked, in 4-bit mode and possibly switched to 1.8 V for a fast UHS
//! mode, all of which needs board-specific clock and regulator control
//! to set up from scratch. So KOS doesn't start over: it deselects the
//! card (CMD7 with address 0), asks it for a new address (CMD3, allowed
//! in the stand-by state that leaves it in), reads its size (CMD9) and
//! selects it again, keeping the firmware's clock, voltage and bus width.
//! If that fails, it falls back to identifying the card from scratch at
//! a slow clock (`full_init`).
//!
//! A Compute Module 5 with eMMC has the eMMC chip on this controller
//! instead (its IO board's SD slot isn't connected), which speaks a
//! slightly different protocol: the host picks the card's address rather
//! than the card, so it can't be asked for a new one (`take_over_emmc`
//! finds the firmware's instead), it powers up with CMD1 rather than
//! ACMD41, and one bigger than 2 GB gives its size in its EXT_CSD block.

use core::ptr::{read_volatile, write_volatile};
use crate::arch::timer::{delay_ms, Instant};
use crate::mm::layout::phys_to_virt;

const BASE: usize = phys_to_virt(0x10_00ff_f000);

// Registers. The 8- and 16-bit ones are reached through the 32-bit word
// that holds them (`write_part`), which this controller is happiest with.
const BLOCK_SIZE_COUNT: usize = 0x04;
const ARGUMENT: usize = 0x08;
const TRANSFER_COMMAND: usize = 0x0C;   // transfer mode | command << 16
const RESPONSE: usize = 0x10;           // four words
const DATA_PORT: usize = 0x20;
const PRESENT_STATE: usize = 0x24;
const HOST_CONTROL: usize = 0x28;       // host control 1, power, ...
const CLOCK_CONTROL: usize = 0x2C;      // clock | timeout << 16 | reset << 24
const INT_STATUS: usize = 0x30;         // normal | error << 16
const INT_ENABLE: usize = 0x34;
const INT_SIGNAL: usize = 0x38;
const HOST_CONTROL2: usize = 0x3C;      // auto CMD errors | host control 2 << 16
const CAPABILITIES: usize = 0x40;

const INHIBIT_CMD: u32 = 1 << 0;
const INHIBIT_DAT: u32 = 1 << 1;

const INT_COMMAND_DONE: u32 = 1 << 0;
const INT_TRANSFER_DONE: u32 = 1 << 1;
const INT_WRITE_READY: u32 = 1 << 4;
const INT_READ_READY: u32 = 1 << 5;
const INT_ERROR: u32 = 1 << 15;

const RESET_CMD_DAT: u32 = (1 << 1) | (1 << 2);
const RESET_ALL: u32 = 1 << 0;

// Command register bits: response type, CRC and index checks, data.
const RESP_NONE: u32 = 0;
const RESP_136: u32 = 0x09;             // R2
const RESP_48: u32 = 0x1A;              // R1, R6, R7
const RESP_48_BUSY: u32 = 0x1B;         // R1b
const RESP_48_NO_CRC: u32 = 0x02;       // R3
const DATA: u32 = 1 << 5;

const TRANSFER_READ: u32 = 1 << 4;

pub struct Sdhci {
    /// The card's address (RCA), for commands aimed at it.
    rca: u32,
    /// Card size in sectors.
    sectors: u64,
    /// Older (SDSC) cards are addressed in bytes, not sectors.
    byte_addressed: bool,
}

fn read(reg: usize) -> u32 {
    unsafe { read_volatile((BASE + reg) as *const u32) }
}

fn write(reg: usize, val: u32) {
    unsafe { write_volatile((BASE + reg) as *mut u32, val) }
}

/// Sets `bits` of `reg` to `val`, keeping the rest.
fn write_part(reg: usize, mask: u32, val: u32) {
    write(reg, read(reg) & !mask | val & mask);
}

/// Waits up to `ms` for `done` to hold.
fn wait(ms: u128, done: impl Fn() -> bool) -> bool {
    let start = Instant::now();
    while !done() {
        if start.elapsed().as_millis() > ms {
            return false;
        }
        core::hint::spin_loop();
    }
    true
}

/// Resets the command and data circuits, e.g. after an error.
fn reset_lines() {
    write_part(CLOCK_CONTROL, 0xFF << 24, RESET_CMD_DAT << 24);
    wait(100, || read(CLOCK_CONTROL) >> 24 & RESET_CMD_DAT == 0);
    write(INT_STATUS, 0xFFFF_FFFF);
}

/// Waits for an interrupt status bit, then clears it. An error clears
/// everything, resets the lines and gives the error bits.
fn wait_status(bit: u32, ms: u128) -> Result<(), u32> {
    if !wait(ms, || read(INT_STATUS) & (bit | INT_ERROR) != 0) {
        reset_lines();
        return Err(0);
    }
    let status = read(INT_STATUS);
    if status & INT_ERROR != 0 {
        reset_lines();
        return Err(status >> 16);
    }
    write(INT_STATUS, bit);
    Ok(())
}

/// Sends a command and waits for its response (the first response word).
/// With `transfer` set, a data transfer follows (see `read_sector`).
fn command(index: u32, arg: u32, flags: u32, transfer: u32) -> Result<u32, u32> {
    let inhibit = if flags & DATA != 0 || flags == RESP_48_BUSY { INHIBIT_CMD | INHIBIT_DAT } else { INHIBIT_CMD };
    if !wait(100, || read(PRESENT_STATE) & inhibit == 0) {
        reset_lines();
        return Err(0);
    }
    write(INT_STATUS, 0xFFFF_FFFF);
    write(ARGUMENT, arg);
    write(TRANSFER_COMMAND, transfer | (index << 8 | flags) << 16);
    wait_status(INT_COMMAND_DONE, 500).inspect_err(|e| {
        log::warn!("sd: CMD{} failed (error bits {:#x})", index, e);
    })?;
    if flags == RESP_48_BUSY {
        wait_status(INT_TRANSFER_DONE, 1000)?;
    }
    Ok(read(RESPONSE))
}

/// An application command (ACMD): CMD55 first.
fn app_command(rca: u32, index: u32, arg: u32, flags: u32) -> Result<u32, u32> {
    command(55, rca << 16, RESP_48, 0)?;
    command(index, arg, flags, 0)
}

impl Sdhci {
    pub fn init() -> Option<Self> {
        let clock = read(CLOCK_CONTROL);
        log::info!(
            "sd: present state {:#x}, host control {:#x}/{:#x}, clock control {:#x}, capabilities {:#x}",
            read(PRESENT_STATE), read(HOST_CONTROL), read(HOST_CONTROL2) >> 16, clock & 0xFFFF, read(CAPABILITIES)
        );
        if read(PRESENT_STATE) & (1 << 16) == 0 {
            log::warn!("sd: no card in the slot");
            return None;
        }
        // Every status bit latches (so we can poll it); none interrupts.
        write(INT_ENABLE, 0xFFFF_FEFF);
        write(INT_SIGNAL, 0);
        reset_lines();
        write_part(CLOCK_CONTROL, 0xFF << 16, 0x0E << 16);  // longest data timeout

        let taken = if clock & (1 << 2) != 0 {
            Self::take_over().or_else(|| {
                log::warn!("sd: not an SD card that takes a new address; trying it as eMMC");
                Self::take_over_emmc()
            })
        } else {
            log::info!("sd: the firmware left the card's clock off");
            None
        };
        let card = taken.or_else(|| {
            log::warn!("sd: couldn't take the card over from the firmware; starting it again");
            Self::full_init().or_else(|| {
                log::warn!("sd: no SD card answered; trying eMMC");
                Self::full_init_emmc()
            })
        })?;
        log::info!(
            "sd: {} MiB card, address {:#x}{}",
            card.sectors / 2048, card.rca, if card.byte_addressed { " (SDSC)" } else { "" }
        );
        Some(card)
    }

    /// Picks the card up where the firmware left it (see the module docs).
    fn take_over() -> Option<Self> {
        // Deselect: nothing answers CMD7 to address 0.
        let _ = command(7, 0, RESP_NONE, 0);
        let rca = command(3, 0, RESP_48, 0).ok()? >> 16;
        Self::finish(rca)
    }

    /// An eMMC the firmware left selected, at whatever address it gave it
    /// (eMMC can only be given one while being identified). CMD9 only gets
    /// an answer from the right address, so try the likely ones.
    fn take_over_emmc() -> Option<Self> {
        let _ = command(7, 0, RESP_NONE, 0);
        let rca = (1..=4).find(|&rca| command(9, rca << 16, RESP_136, 0).is_ok())?;
        log::info!("sd: eMMC at address {:#x}", rca);
        Self::finish_emmc(rca)
    }

    /// Selects an eMMC and reads its size from its EXT_CSD.
    fn finish_emmc(rca: u32) -> Option<Self> {
        command(7, rca << 16, RESP_48_BUSY, 0).ok()?;
        let mut ext_csd = [0u8; 512];
        if !read_block(8, 0, &mut ext_csd) {       // SEND_EXT_CSD
            log::error!("sd: couldn't read the eMMC's EXT_CSD");
            return None;
        }
        // SEC_COUNT: 512-byte sectors, for anything over 2 GB (which is
        // sector addressed). Smaller, byte-addressed eMMC isn't handled.
        let sectors = u32::from_le_bytes(ext_csd[212..216].try_into().unwrap()) as u64;
        if sectors == 0 {
            log::error!("sd: eMMC of 2 GB or less; not supported");
            return None;
        }
        Some(Sdhci { rca, sectors, byte_addressed: false })
    }

    /// Reads the card's size, selects it, and makes sure it uses 512-byte
    /// blocks.
    fn finish(rca: u32) -> Option<Self> {
        command(9, rca << 16, RESP_136, 0).ok()?;
        let csd = [read(RESPONSE), read(RESPONSE + 4), read(RESPONSE + 8), read(RESPONSE + 12)];
        // The controller drops the CRC byte, so CSD bit n is response bit
        // n - 8.
        let (sectors, byte_addressed) = match csd[3] >> 22 & 3 {
            0 => {
                let c_size = (csd[2] & 3) << 10 | csd[1] >> 22;
                let mult = csd[1] >> 7 & 7;
                let block_len = csd[2] >> 8 & 0xF;
                let bytes = (c_size as u64 + 1) << (mult + 2) << block_len;
                (bytes / 512, true)
            }
            _ => (((csd[1] >> 8 & 0x3F_FFFF) as u64 + 1) * 1024, false),
        };
        command(7, rca << 16, RESP_48_BUSY, 0).ok()?;
        if byte_addressed {
            command(16, 512, RESP_48, 0).ok()?;
        }
        Some(Sdhci { rca, sectors, byte_addressed })
    }

    /// Identifies the card from scratch: resets the controller, runs the
    /// card's clock at 400 kHz for identification and 25 MHz after, and
    /// switches it to 4-bit transfers. Keeps the firmware's signalling
    /// voltage, since the card stays at 1.8 V once switched until it's
    /// powered off.
    fn full_init() -> Option<Self> {
        let base_mhz = restart_controller()?;
        command(0, 0, RESP_NONE, 0).ok()?;
        let v2 = command(8, 0x1AA, RESP_48, 0).is_ok_and(|r| r & 0xFFF == 0x1AA);
        let arg = if v2 { 0x40FF_8000 } else { 0x00FF_8000 };  // high capacity, 2.7-3.6 V
        let start = Instant::now();
        loop {
            let ocr = app_command(0, 41, arg, RESP_48_NO_CRC).ok()?;
            if ocr & (1 << 31) != 0 {
                break;
            }
            if start.elapsed().as_millis() > 1000 {
                log::error!("sd: the card never finished powering up");
                return None;
            }
            delay_ms(10);
        }
        command(2, 0, RESP_136, 0).ok()?;
        let rca = command(3, 0, RESP_48, 0).ok()? >> 16;
        set_clock(base_mhz * 1000, 25_000)?;
        let card = Self::finish(rca)?;
        app_command(rca, 6, 2, RESP_48).ok()?;          // 4-bit bus
        write_part(HOST_CONTROL, 1 << 1, 1 << 1);
        Some(card)
    }

    /// Identifies an eMMC from scratch, like `full_init`. Stays on a 1-bit
    /// bus at 25 MHz: slow, but needs nothing switched on the chip.
    fn full_init_emmc() -> Option<Self> {
        let base_mhz = restart_controller()?;
        command(0, 0, RESP_NONE, 0).ok()?;
        let start = Instant::now();
        loop {
            // Sector addressing, 1.7-1.95 V and 2.7-3.6 V.
            let ocr = command(1, 0x40FF_8080, RESP_48_NO_CRC, 0).ok()?;
            if ocr & (1 << 31) != 0 {
                break;
            }
            if start.elapsed().as_millis() > 1000 {
                log::error!("sd: the eMMC never finished powering up");
                return None;
            }
            delay_ms(10);
        }
        command(2, 0, RESP_136, 0).ok()?;
        let rca = 1;
        command(3, rca << 16, RESP_48, 0).ok()?;        // eMMC: the host picks
        set_clock(base_mhz * 1000, 25_000)?;
        Self::finish_emmc(rca)
    }

    fn address(&self, sector: u64) -> u32 {
        if self.byte_addressed { (sector * 512) as u32 } else { sector as u32 }
    }

    fn transfer(&self, sector: u64, read_into: Option<&mut [u8; 512]>, write_from: Option<&[u8; 512]>) -> bool {
        if sector >= self.sectors {
            return false;
        }
        let started = crate::arch::timer::uptime_ms();
        write(BLOCK_SIZE_COUNT, 1 << 16 | 512);
        let reading = read_into.is_some();
        let (index, mode, ready) = if reading {
            (17, TRANSFER_READ, INT_READ_READY)
        } else {
            (24, 0, INT_WRITE_READY)
        };
        let ok = command(index, self.address(sector), RESP_48 | DATA, mode).is_ok()
            && wait_status(ready, 1000).is_ok()
            && {
                if let Some(buf) = read_into {
                    for word in buf.chunks_exact_mut(4) {
                        word.copy_from_slice(&read(DATA_PORT).to_le_bytes());
                    }
                } else if let Some(buf) = write_from {
                    for word in buf.chunks_exact(4) {
                        write(DATA_PORT, u32::from_le_bytes(word.try_into().unwrap()));
                    }
                }
                // For a write this also waits out the card's programming.
                wait_status(INT_TRANSFER_DONE, 2000).is_ok()
            };
        crate::stats::inc(if reading { &crate::stats::DISK_READS } else { &crate::stats::DISK_WRITES });
        log::trace!("{} sector {} {} ({} ms)", if reading { "read" } else { "write" }, sector,
            if ok { "ok" } else { "FAILED" }, crate::arch::timer::uptime_ms() - started);
        if !ok {
            log::error!("sd: {} of sector {} failed", if reading { "read" } else { "write" }, sector);
        }
        ok
    }
}

/// Resets the controller for identifying a card from scratch, at 400 kHz.
/// Keeps the firmware's power and signalling voltage, since the card
/// stays at 1.8 V once switched until it's powered off. Gives the
/// controller's base clock in MHz.
fn restart_controller() -> Option<u32> {
    let base_mhz = read(CAPABILITIES) >> 8 & 0xFF;
    if base_mhz == 0 {
        log::error!("sd: the controller doesn't say its clock speed");
        return None;
    }
    let host2 = read(HOST_CONTROL2) & (0xFFFF << 16);
    let power = read(HOST_CONTROL) & (0xFF << 8);
    write_part(CLOCK_CONTROL, 0xFF << 24, RESET_ALL << 24);
    wait(100, || read(CLOCK_CONTROL) >> 24 & RESET_ALL == 0);
    write_part(HOST_CONTROL, 0xFF << 8, power);
    write_part(HOST_CONTROL2, 0xFFFF << 16, host2 & (1 << 19));  // 1.8 V, no UHS mode
    write(INT_ENABLE, 0xFFFF_FEFF);
    write(INT_SIGNAL, 0);
    write_part(CLOCK_CONTROL, 0xFF << 16, 0x0E << 16);
    set_clock(base_mhz * 1000, 400)?;
    Some(base_mhz)
}

/// Reads the one 512-byte block that command `index` sends (CMD17, or
/// eMMC's SEND_EXT_CSD).
fn read_block(index: u32, arg: u32, buf: &mut [u8; 512]) -> bool {
    write(BLOCK_SIZE_COUNT, 1 << 16 | 512);
    command(index, arg, RESP_48 | DATA, TRANSFER_READ).is_ok()
        && wait_status(INT_READ_READY, 1000).is_ok()
        && {
            for word in buf.chunks_exact_mut(4) {
                word.copy_from_slice(&read(DATA_PORT).to_le_bytes());
            }
            wait_status(INT_TRANSFER_DONE, 1000).is_ok()
        }
}

/// Runs the card's clock at no more than `khz`, from the controller's
/// `base_khz`, using its divide-by-2N clock (SDHCI 3.0).
fn set_clock(base_khz: u32, khz: u32) -> Option<()> {
    write_part(CLOCK_CONTROL, 0xFFFF, 0);
    let n = base_khz.div_ceil(2 * khz).min(0x3FF);
    let divider = (n & 0xFF) << 8 | (n >> 8 & 3) << 6;
    write_part(CLOCK_CONTROL, 0xFFFF, divider | 1);    // internal clock on
    if !wait(100, || read(CLOCK_CONTROL) & (1 << 1) != 0) {
        log::error!("sd: the clock never settled");
        return None;
    }
    write_part(CLOCK_CONTROL, 1 << 2, 1 << 2);          // and out to the card
    delay_ms(2);
    Some(())
}

impl super::BlockDevice for Sdhci {
    fn read_sector(&self, sector: u64, buf: &mut [u8; 512]) -> bool {
        self.transfer(sector, Some(buf), None)
    }

    fn write_sector(&self, sector: u64, buf: &[u8; 512]) -> bool {
        self.transfer(sector, None, Some(buf))
    }

    fn capacity_sectors(&self) -> u64 {
        self.sectors
    }
}
