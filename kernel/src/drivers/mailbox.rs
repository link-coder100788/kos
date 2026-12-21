//! The Raspberry Pi's firmware mailbox: messages to the VideoCore, which
//! runs the Pi's firmware. KOS uses it for the screen (`Framebuffer`).
//!
//! A message is a list of "tags" in memory the VideoCore can read; the
//! address goes in the mailbox and the firmware writes its answers into
//! the same memory. That memory is `MAILBOX_PAGE`, in the bootloader's
//! image, below 1 GiB, and mapped as device memory, so neither side's
//! caches get in the way.
//!
//! On the Pi 5 the VideoCore sees memory at its physical addresses; older
//! Pis added 0xC000_0000. `call` tries the first and falls back to the
//! second, so whichever the firmware wants is found once and remembered.

use core::ptr::{read_volatile, write_volatile};
use core::sync::atomic::{AtomicU32, Ordering};
use crate::arch::timer::Instant;
use crate::mm::layout::{phys_to_virt, MAILBOX_PAGE};
use crate::std::lock::mutex::Mutex;

const BASE: usize = phys_to_virt(0x10_7c01_3880);
/// Answers from the VideoCore (mailbox 0).
const READ: usize = BASE + 0x00;
const READ_STATUS: usize = BASE + 0x18;
/// Messages to the VideoCore (mailbox 1).
const WRITE: usize = BASE + 0x20;
const WRITE_STATUS: usize = BASE + 0x38;
const FULL: u32 = 1 << 31;
const EMPTY: u32 = 1 << 30;
/// The property channel: tag lists, ARM to VideoCore.
const CHANNEL: u32 = 8;

const REQUEST: u32 = 0;
const RESPONSE_OK: u32 = 0x8000_0000;

// Tags (id, value buffer bytes, values...).
const ALLOCATE_BUFFER: u32 = 0x0004_0001;
const RELEASE_BUFFER: u32 = 0x0004_8001;
const SET_PHYSICAL_SIZE: u32 = 0x0004_8003;
const SET_VIRTUAL_SIZE: u32 = 0x0004_8004;
const SET_DEPTH: u32 = 0x0004_8005;
const SET_PIXEL_ORDER: u32 = 0x0004_8006;
const GET_PITCH: u32 = 0x0004_0008;
const GET_PHYSICAL_SIZE: u32 = 0x0004_0003;
const GET_DEPTH: u32 = 0x0004_0005;
const GET_PIXEL_ORDER: u32 = 0x0004_0006;

/// What gets added to a physical address for the VideoCore, once known
/// (`u32::MAX` until then).
static BUS_OFFSET: AtomicU32 = AtomicU32::new(u32::MAX);
static LOCK: Mutex<()> = Mutex::new(());

/// Sends the tags in `words` (each tag: id, value buffer size in bytes, 0,
/// values) and copies the firmware's answers back into it. Returns
/// whether the firmware took the message.
pub fn call(words: &mut [u32]) -> bool {
    let _guard = LOCK.lock();
    match BUS_OFFSET.load(Ordering::Relaxed) {
        u32::MAX => {
            for offset in [0, 0xC000_0000] {
                if send(words, offset) {
                    log::info!("mailbox: the VideoCore sees memory at physical + {:#x}", offset);
                    BUS_OFFSET.store(offset, Ordering::Relaxed);
                    return true;
                }
            }
            log::warn!("mailbox: no answer from the firmware");
            false
        }
        offset => send(words, offset),
    }
}

fn send(words: &mut [u32], offset: u32) -> bool {
    let page = phys_to_virt(MAILBOX_PAGE) as *mut u32;
    // Header (total size, request code), the tags, then an end tag.
    let len = words.len() + 3;
    assert!(len * 4 <= crate::mm::layout::PAGE_SIZE, "mailbox message too long");
    unsafe {
        write_volatile(page, (len * 4) as u32);
        write_volatile(page.add(1), REQUEST);
        for (i, &w) in words.iter().enumerate() {
            write_volatile(page.add(2 + i), w);
        }
        write_volatile(page.add(len - 1), 0);
        core::arch::asm!("dsb sy");

        let message = MAILBOX_PAGE as u32 + offset | CHANNEL;
        while read_volatile(WRITE_STATUS as *const u32) & FULL != 0 {}
        write_volatile(WRITE as *mut u32, message);

        // A message at an address the VideoCore can't read never gets an
        // answer, so give up after a while.
        let start = Instant::now();
        loop {
            if read_volatile(READ_STATUS as *const u32) & EMPTY == 0
                && read_volatile(READ as *const u32) == message
            {
                break;
            }
            if start.elapsed().as_millis() > 500 {
                log::warn!("mailbox: no answer to a message at bus address {:#x}", message & !0xF);
                return false;
            }
        }
        let code = read_volatile(page.add(1));
        if code != RESPONSE_OK {
            // Each tag's third word gets bit 31 set if the firmware
            // handled it, so the answer shows where it stopped.
            let mut answer = [0u32; 32];
            let n = words.len().min(answer.len());
            for (i, w) in answer[..n].iter_mut().enumerate() {
                *w = read_volatile(page.add(2 + i));
            }
            log::warn!("mailbox: the firmware answered {:#x} (not {:#x}); tags sent {:x?}, answered {:x?}",
                code, RESPONSE_OK, words, &answer[..n]);
            return false;
        }
        for (i, w) in words.iter_mut().enumerate() {
            *w = read_volatile(page.add(2 + i));
        }
    }
    true
}

const GET_BOARD_REVISION: u32 = 0x0001_0002;

/// Asks the firmware which board this is, and logs it: a harmless first
/// message that shows whether the mailbox works at all.
pub fn log_board() {
    let mut words = [GET_BOARD_REVISION, 4, 0, 0];
    if !call(&mut words) {
        return;
    }
    let revision = words[3];
    // New-style revision codes: type in bits 4-11, memory in 20-22.
    let model = match revision >> 4 & 0xFF {
        0x17 => "Raspberry Pi 5",
        0x18 => "Compute Module 5",
        0x19 => "Compute Module 5 Lite",
        _ => "an unknown board",
    };
    log::info!("mailbox: board revision {:#x}: {}, {} MiB RAM", revision, model, 256u32 << (revision >> 20 & 7));
}

/// A screen the firmware scans out.
pub struct Framebuffer {
    /// Physical address and size in bytes.
    pub phys: usize,
    pub size: usize,
    /// Its real size in pixels and bits per pixel (16 or 32), which may
    /// not be what was asked for.
    pub width: usize,
    pub height: usize,
    pub depth: u32,
    /// Bytes from one row to the next.
    pub pitch: usize,
    /// Whether pixels are 0x00BBGGRR rather than KOS's 0x00RRGGBB.
    pub rgb: bool,
}

/// Asks the firmware for a `width` x `height`, 32 bits per pixel screen.
pub fn allocate_framebuffer(width: usize, height: usize) -> Result<Framebuffer, &'static str> {
    let (w, h) = (width as u32, height as u32);
    #[rustfmt::skip]
    let mut m = [
        SET_PHYSICAL_SIZE, 8, 0, w, h,
        SET_VIRTUAL_SIZE, 8, 0, w, h,
        SET_DEPTH, 4, 0, 32,
        SET_PIXEL_ORDER, 4, 0, 0,   // 0: blue in the low byte, like KOS
        ALLOCATE_BUFFER, 8, 0, 4096, 0,
        GET_PITCH, 4, 0, 0,
    ];
    if !call(&mut m) {
        return Err("the firmware refused the screen mode");
    }
    if m[21] == 0 {
        return Err("the firmware gave no framebuffer");
    }
    // The Pi 5's firmware keeps the mode it set up at boot (the screen's
    // own resolution, at config.txt's framebuffer_depth) whatever was
    // asked, and may echo the request back. So ask what it really is.
    #[rustfmt::skip]
    let mut mode = [
        GET_PHYSICAL_SIZE, 8, 0, 0, 0,
        GET_DEPTH, 4, 0, 0,
        GET_PIXEL_ORDER, 4, 0, 0,
        GET_PITCH, 4, 0, 0,
    ];
    if !call(&mut mode) {
        return Err("the firmware wouldn't say what screen mode it set");
    }
    let (size, pitch) = (m[22] as usize, mode[16] as usize);
    let (mut width, mut height, mut depth) = (mode[3] as usize, mode[4] as usize, mode[8]);
    // Even those answers echo the request on a Pi 5: its framebuffer is
    // the bootloader's diagnostic screen, always 640x480, 1280x720 or
    // 1920x1080, at config.txt's framebuffer_depth (raspberrypi/firmware
    // issue 1904). Only the pitch and size are real, and with so few
    // modes they're enough: rows = size / pitch, which gives the width,
    // and pitch / width the bytes per pixel.
    if pitch > 0 && size % pitch == 0 {
        let rows = size / pitch;
        let cols = match rows { 480 => 640, 720 => 1280, 1080 => 1920, _ => 0 };
        if cols > 0 && pitch % cols == 0 && matches!(pitch / cols, 2 | 4) {
            (width, height, depth) = (cols, rows, (pitch / cols * 8) as u32);
        }
    }
    log::info!(
        "mailbox: asked for {}x{}x32, firmware says {}x{}x{}; screen is {}x{}x{}, pixel order {}, buffer {:#x} ({} bytes), pitch {}",
        w, h, mode[3], mode[4], mode[8], width, height, depth, mode[12], m[21], size, pitch
    );
    Ok(Framebuffer {
        // The firmware may answer with its own (bus) address for it.
        phys: (m[21] & 0x3FFF_FFFF) as usize,
        size,
        width,
        height,
        depth,
        pitch,
        rgb: mode[12] == 1,
    })
}

pub fn release_framebuffer() {
    let mut m = [RELEASE_BUFFER, 0, 0];
    call(&mut m);
}
