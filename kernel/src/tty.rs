//! The console's terminal settings (termios), shared by whoever reads it,
//! as on Unix: a program changes them with tcsetattr, and they hold for
//! the console until a foreground program changes them again, or the
//! shell gets the console back (`reset`).
//!
//! What KOS acts on:
//! - `ICANON`: on, a read takes a line typed with echo and backspace
//!   editing (`Uart::read_s`); off, it takes the bytes as they come, with
//!   `VMIN` and `VTIME` saying how long to wait for them.
//! - `ECHO`: off, nothing typed is shown (a password).
//! - `ISIG`: off, Ctrl+C (`VINTR`) is a byte like any other, instead of
//!   ending (or signalling) the foreground program.
//! - `ICRNL` / `INLCR` / `IGNCR`: carriage return and newline
//!   translations for raw reads (Enter sends '\r').
//!
//! Everything else is kept and handed back but changes nothing (output is
//! always '\n' -> "\r\n" on the serial port).

use core::sync::atomic::{AtomicBool, AtomicU8, Ordering};
use crate::std::lock::irq_mutex::IrqMutex;

/// The libc's `struct termios` (termios.h), 60 bytes.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Termios {
    pub iflag: u32,
    pub oflag: u32,
    pub cflag: u32,
    pub lflag: u32,
    pub line: u8,
    pub cc: [u8; NCCS],
    pub ispeed: u32,
    pub ospeed: u32,
}

const NCCS: usize = 32;

// c_cc indexes.
pub const VINTR: usize = 0;
pub const VQUIT: usize = 1;
pub const VERASE: usize = 2;
pub const VKILL: usize = 3;
pub const VEOF: usize = 4;
pub const VTIME: usize = 5;
pub const VMIN: usize = 6;
pub const VEOL: usize = 11;
pub const VWERASE: usize = 14;
pub const VLNEXT: usize = 15;

// c_iflag.
pub const INLCR: u32 = 0o100;
pub const IGNCR: u32 = 0o200;
pub const ICRNL: u32 = 0o400;
pub const ISTRIP: u32 = 0o40;
const IXON: u32 = 0o2000;
pub const IUTF8: u32 = 0o40000;
// c_oflag.
pub const OPOST: u32 = 0o1;
pub const ONLCR: u32 = 0o4;
// c_cflag.
const CS8: u32 = 0o60;
const CREAD: u32 = 0o200;
// c_lflag.
pub const ISIG: u32 = 0o1;
pub const ICANON: u32 = 0o2;
pub const ECHO: u32 = 0o10;
pub const ECHOE: u32 = 0o20;
pub const ECHOK: u32 = 0o40;
pub const ECHONL: u32 = 0o100;
pub const NOFLSH: u32 = 0o200;
pub const ECHOCTL: u32 = 0o1000;
pub const ECHOKE: u32 = 0o4000;
pub const IEXTEN: u32 = 0o100000;
const B38400: u32 = 0o17;

/// A line at a time, with echo and Ctrl+C: what the shell gives programs.
pub const DEFAULT: Termios = Termios {
    iflag: ICRNL | IXON | IUTF8,
    oflag: OPOST | ONLCR,
    cflag: CS8 | CREAD,
    lflag: ISIG | ICANON | ECHO | ECHOE | ECHOK | IEXTEN,
    line: 0,
    // ^C ^\ DEL ^U ^D, VTIME 0, VMIN 1, -, ^Q ^S ^Z
    cc: [3, 28, 127, 21, 4, 0, 1, 0, 17, 19, 26, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0],
    ispeed: B38400,
    ospeed: B38400,
};

static MODE: IrqMutex<Termios> = IrqMutex::new(DEFAULT);
/// Copies of what the UART interrupt needs (it mustn't take a lock).
static SIGNALS: AtomicBool = AtomicBool::new(true);
static INTR: AtomicU8 = AtomicU8::new(3);
static CANONICAL: AtomicBool = AtomicBool::new(true);

pub fn get() -> Termios {
    *MODE.lock()
}

pub fn set(t: &Termios) {
    *MODE.lock() = *t;
    SIGNALS.store(t.lflag & ISIG != 0, Ordering::Release);
    INTR.store(t.cc[VINTR], Ordering::Release);
    CANONICAL.store(t.lflag & ICANON != 0, Ordering::Release);
    crate::fd::POLL_WAKE.wake_all();
}

/// Back to a line at a time with echo, once the shell has the console
/// again (a program in raw mode may have ended without restoring it).
pub fn reset() {
    set(&DEFAULT);
}

/// Whether `byte` typed now should interrupt the foreground program.
/// Safe from IRQ context.
pub fn is_interrupt(byte: u8) -> bool {
    SIGNALS.load(Ordering::Acquire) && byte != 0 && byte == INTR.load(Ordering::Acquire)
}

/// Whether reads take whole lines (`ICANON`).
pub fn canonical() -> bool {
    CANONICAL.load(Ordering::Acquire)
}

impl Termios {
    pub fn echo(&self) -> bool {
        self.lflag & ECHO != 0
    }

    /// VMIN: how many bytes a raw read waits for.
    pub fn min(&self) -> usize {
        self.cc[VMIN] as usize
    }

    /// VTIME in milliseconds (it counts tenths of a second), 0 for none.
    pub fn time_ms(&self) -> u64 {
        self.cc[VTIME] as u64 * 100
    }

    /// The input translations: Some(byte) as the program sees it, or None
    /// if it's dropped.
    pub fn translate(&self, b: u8) -> Option<u8> {
        match b {
            b'\r' if self.iflag & IGNCR != 0 => None,
            b'\r' if self.iflag & ICRNL != 0 => Some(b'\n'),
            b'\n' if self.iflag & INLCR != 0 => Some(b'\r'),
            _ => Some(b),
        }
    }
}
