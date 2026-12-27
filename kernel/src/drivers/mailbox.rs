//! The Raspberry Pi's firmware mailbox: messages to the VideoCore, which
//! runs the Pi's firmware. KOS uses it for the screen (`Framebuffer`),
//! and for the temperature and CPU clock (`power_status`, `set_arm_clock`).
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
const SET_PHYSICAL_SIZE: u32 = 0x0004_8003;
const SET_VIRTUAL_SIZE: u32 = 0x0004_8004;
const SET_DEPTH: u32 = 0x0004_8005;
const SET_PIXEL_ORDER: u32 = 0x0004_8006;
const GET_PITCH: u32 = 0x0004_0008;
const GET_PHYSICAL_SIZE: u32 = 0x0004_0003;
const GET_DEPTH: u32 = 0x0004_0005;
const GET_PIXEL_ORDER: u32 = 0x0004_0006;

const GET_TEMPERATURE: u32 = 0x0003_0006;
const GET_CLOCK_RATE: u32 = 0x0003_0002;
const GET_MAX_CLOCK_RATE: u32 = 0x0003_0004;
const GET_MIN_CLOCK_RATE: u32 = 0x0003_0007;
const GET_THROTTLED: u32 = 0x0003_0046;
const SET_CLOCK_RATE: u32 = 0x0003_8002;
/// The clock ids those take: 3 is the CPU cores' (all four share it).
const ARM_CLOCK: u32 = 3;
/// A tag's third word in the answer: bit 31 set if the firmware handled
/// it. A tag it doesn't know is skipped without failing the message, which
/// would leave our request in the value slots.
const TAG_ANSWERED: u32 = 0x8000_0000;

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

const GET_BOARD_MAC_ADDRESS: u32 = 0x0001_0003;

/// The board's Ethernet MAC address, as the firmware gives it to Linux.
pub fn board_mac() -> Option<[u8; 6]> {
    let mut words = [GET_BOARD_MAC_ADDRESS, 8, 0, 0, 0];
    if !call(&mut words) || words[2] & TAG_ANSWERED == 0 {
        return None;
    }
    let mut mac = [0u8; 6];
    let bytes = [words[3].to_le_bytes(), words[4].to_le_bytes()].concat();
    mac.copy_from_slice(&bytes[..6]);
    (mac != [0; 6] && mac != [0xff; 6]).then_some(mac)
}

/// What the firmware says about temperature and the CPU clock, for the
/// `power` command and the clock governor. Each is None if the firmware
/// didn't answer that tag.
pub struct PowerStatus {
    /// SoC temperature in thousandths of a degree C.
    pub millicelsius: Option<u32>,
    /// The CPU clock now, and the slowest and fastest it may run, in Hz.
    pub arm_hz: Option<u32>,
    pub arm_min_hz: Option<u32>,
    pub arm_max_hz: Option<u32>,
    /// `vcgencmd get_throttled`'s bits: 0 under-voltage, 1 clock capped,
    /// 2 throttled, 3 soft temperature limit; 16-19 the same, at any time
    /// since boot.
    pub throttled: Option<u32>,
}

/// Asks the firmware for everything in `PowerStatus`, in one message.
/// Don't call it from an interrupt: `call` can wait for the firmware.
pub fn power_status() -> Option<PowerStatus> {
    #[rustfmt::skip]
    let mut m = [
        GET_TEMPERATURE,    8, 0, 0, 0,          // 0..5: sensor 0, temperature at [4]
        GET_CLOCK_RATE,     8, 0, ARM_CLOCK, 0,  // 5..10: Hz at [9]
        GET_MIN_CLOCK_RATE, 8, 0, ARM_CLOCK, 0,  // 10..15: Hz at [14]
        GET_MAX_CLOCK_RATE, 8, 0, ARM_CLOCK, 0,  // 15..20: Hz at [19]
        GET_THROTTLED,      4, 0, 0,             // 20..24: flags at [23]
    ];
    if !call(&mut m) {
        return None;
    }
    let answer = |code: usize, value: usize| (m[code] & TAG_ANSWERED != 0).then_some(m[value]);
    Some(PowerStatus {
        millicelsius: answer(2, 4),
        arm_hz: answer(7, 9),
        arm_min_hz: answer(12, 14),
        arm_max_hz: answer(17, 19),
        throttled: answer(22, 23),
    })
}

/// Asks the firmware to run the CPU cores at `hz` (it sets the voltage to
/// match). Returns the rate it actually set, which may be rounded or
/// clamped. The generic timer runs from its own fixed clock, so time
/// keeping doesn't notice.
pub fn set_arm_clock(hz: u32) -> Option<u32> {
    // Clock, rate, and "skip turbo" (0: let the firmware set the voltage).
    let mut m = [SET_CLOCK_RATE, 12, 0, ARM_CLOCK, hz, 0];
    if !call(&mut m) || m[2] & TAG_ANSWERED == 0 {
        return None;
    }
    Some(m[4])
}

/// How often the governor looks at how busy the cores are.
const GOVERNOR_MS: u64 = 100;
/// Busier than this (percent) on any core: full speed at once.
const GOVERNOR_UP: u64 = 70;
/// Less busy than this on every core: a step slower.
const GOVERNOR_DOWN: u64 = 30;

/// The CPU clock governor, a kernel task on the Pi: every `GOVERNOR_MS`
/// it sets the CPU clock from the `power.cpu` setting. "ondemand" goes to
/// full speed as soon as any core is busy and steps back down, a quarter
/// of the range at a time, once they're all mostly idle; "performance"
/// and "powersave" pin it at the fastest or slowest the firmware allows.
/// The four cores share one clock, so the busiest core decides. Only cores
/// with a scheduler are measured: the thread and async cores keep no
/// accounts.
pub extern "C" fn clock_governor_task() -> ! {
    use crate::scheduler::{self, wait::sleep_ms};
    let limits = power_status().and_then(|s| Some((s.arm_min_hz?, s.arm_max_hz?, s.arm_hz?)));
    let Some((min, max, mut now)) = limits else {
        log::warn!("power: the firmware won't say the CPU clock's range; no clock governor");
        loop { sleep_ms(60_000) }
    };
    log::info!("power: CPU clock {} MHz, range {}-{} MHz", now / 1_000_000, min / 1_000_000, max / 1_000_000);
    let step = ((max - min) / 4).max(1);
    let mut last: alloc::vec::Vec<(usize, u64, u64)> = alloc::vec::Vec::new();
    let mut mode = alloc::string::String::new();
    let mut generation = u32::MAX;
    loop {
        sleep_ms(GOVERNOR_MS);
        if crate::settings::generation() != generation {
            generation = crate::settings::generation();
            mode = crate::settings::get("power.cpu");
        }
        // Busy percent over the last interval, on the busiest core.
        let counts: alloc::vec::Vec<_> = scheduler::scheduler_cores().into_iter()
            .map(|c| (c, scheduler::all_ticks(c), scheduler::idle_ticks(c)))
            .collect();
        let busy = counts.iter().filter_map(|&(c, all, idle)| {
            let &(_, all0, idle0) = last.iter().find(|l| l.0 == c)?;
            let ticks = all.saturating_sub(all0);
            (ticks > 0).then(|| (ticks - idle.saturating_sub(idle0).min(ticks)) * 100 / ticks)
        }).max().unwrap_or(0);
        last = counts;
        let target = match mode.as_str() {
            "performance" => max,
            "powersave" => min,
            _ if busy >= GOVERNOR_UP => max,
            _ if busy < GOVERNOR_DOWN => now.saturating_sub(step).max(min),
            _ => now,
        };
        if target != now {
            match set_arm_clock(target) {
                Some(set) => {
                    log::debug!("power: CPU {}% busy, clock {} -> {} MHz", busy, now / 1_000_000, set / 1_000_000);
                    now = set;
                }
                None => log::warn!("power: the firmware refused CPU clock {} MHz", target / 1_000_000),
            }
        }
    }
}

/// The `power` command: temperature, CPU clock and throttling.
pub fn print_power() {
    let Some(s) = power_status() else {
        crate::println!("power: the firmware didn't answer");
        return;
    };
    let unknown = || alloc::string::String::from("?");
    let mhz = |hz: Option<u32>| hz.map_or_else(unknown, |hz| alloc::format!("{}", hz / 1_000_000));
    match s.millicelsius {
        Some(m) => crate::println!("temperature  {}.{} C", m / 1000, m % 1000 / 100),
        None => crate::println!("temperature  ?"),
    }
    crate::println!("cpu clock    {} MHz (range {}-{} MHz), power.cpu = {}",
        mhz(s.arm_hz), mhz(s.arm_min_hz), mhz(s.arm_max_hz), crate::settings::get("power.cpu"));
    let Some(t) = s.throttled else {
        crate::println!("throttled    ?");
        return;
    };
    const NAMES: [&str; 4] = ["under-voltage", "clock capped", "throttled", "temperature limit"];
    let list = |bits: u32| {
        let names: alloc::vec::Vec<&str> = (0..4).filter(|b| bits & (1 << b) != 0).map(|b| NAMES[b]).collect();
        if names.is_empty() { alloc::string::String::from("no") } else { names.join(", ") }
    };
    crate::println!("throttled    now: {}; since boot: {} ({:#x})", list(t), list(t >> 16), t);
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
