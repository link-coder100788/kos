//! PL011 UART: the serial console.
//!
//! Output goes to the UART and to `ui::console` (shown in the Terminal
//! window). Input comes from two places: bytes received by the UART
//! interrupt, and keys typed into the Terminal window (`feed_input`).
//! The shell reads it, or the foreground program while one is running.
//!
//! Ctrl+C (byte 0x03) is caught as it arrives: with a foreground program
//! running, it kills the program, even one that isn't reading input. At
//! the shell prompt it cancels the line being typed.
//!
//! On a Raspberry Pi 5 the console is the PL011 on GPIO 14/15 (RP1's
//! uart0; header pins 8 and 10), or with the `pi5-debug-uart` feature the
//! one on the 3-pin debug connector. The firmware has already set either
//! to 115200 baud. RP1's interrupts only reach the GIC through PCIe, so
//! there the timer tick polls for input instead (`poll_rx`).

use core::fmt;
use core::fmt::Write;
use core::fmt::Arguments;
use core::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use crate::scheduler::wait::WaitQueue;
use crate::std::sync::spsc::SpscQueue;
use core::ptr::read_volatile;
use core::ptr::write_volatile;
use core::arch::asm;
use alloc::boxed::Box;
use alloc::string::String;
use crate::mm::layout::phys_to_virt;

/// The UART's registers, physically.
#[cfg(not(feature = "pi5"))]
pub const BASE: usize = 0x0900_0000;
#[cfg(all(feature = "pi5", not(feature = "pi5-debug-uart")))]
pub const BASE: usize = 0x1c_0003_0000;
#[cfg(feature = "pi5-debug-uart")]
pub const BASE: usize = 0x10_7d00_1000;

const UART0_BASE: usize = phys_to_virt(BASE);
const UART0_DR: *mut u32 = UART0_BASE as *mut u32;
const UART0_FR: *mut u32 = (UART0_BASE + 0x18) as *mut u32;
const UART0_IMSC: *mut u32 = (UART0_BASE + 0x38) as *mut u32;
const UART0_ICR: *mut u32 = (UART0_BASE + 0x44) as *mut u32;
const FR_RXFE: u32 = 1 << 4;
const FR_TXFF: u32 = 1 << 5;
/// Receive and receive-timeout interrupts.
const INT_RX: u32 = (1 << 4) | (1 << 6);

/// Bytes received by the UART interrupt (its only producer).
static RX: SpscQueue<u8, 1024> = SpscQueue::new();
/// Bytes typed into the Terminal window (the UI task is the only producer).
static TERMINAL_RX: SpscQueue<u8, 8192> = SpscQueue::new();
static RX_WAIT: WaitQueue = WaitQueue::new();

/// Turns on receive interrupts (or, on the Pi, polling from the timer
/// tick). Until then nothing reads the UART.
pub fn init_irq() {
    #[cfg(not(feature = "pi5"))]
    unsafe {
        write_volatile(UART0_ICR, 0x7ff);
        write_volatile(UART0_IMSC, INT_RX);
        crate::arch::gic::register(crate::arch::gic::UART_IRQ, uart_irq);
    }
    #[cfg(feature = "pi5")]
    POLLING.store(true, Ordering::Release);
}

#[cfg(feature = "pi5")]
static POLLING: AtomicBool = AtomicBool::new(false);

/// Takes whatever has arrived. Core 0's timer tick only (RX has one
/// producer); 100 ticks a second empty the 32-byte FIFO well before it
/// fills at 115200 baud.
#[cfg(feature = "pi5")]
pub fn poll_rx() {
    if POLLING.load(Ordering::Acquire) && unsafe { read_volatile(UART0_FR) } & FR_RXFE == 0 {
        uart_irq();
    }
}

fn uart_irq() {
    unsafe {
        // Clear first, then drain: a byte that arrives after the last read
        // raises a fresh interrupt instead of having its interrupt cleared.
        write_volatile(UART0_ICR, INT_RX);
        while read_volatile(UART0_FR) & FR_RXFE == 0 {
            let byte = read_volatile(UART0_DR) as u8;
            if !interrupts_program(byte) {
                // Dropped if nobody has read the last 1024 bytes.
                let _ = RX.push(byte);
            }
        }
    }
    RX_WAIT.wake_all();
    crate::fd::POLL_WAKE.wake_all();
}

/// Wakes whoever is reading the console, to look at their `stop`
/// condition again (see `Uart::read_s_unless`).
pub fn wake_reader() {
    RX_WAIT.wake_all();
}

/// Delivers a byte typed into the Terminal window to the console reader,
/// as if it had come in over the serial port. UI task only.
pub fn feed_input(byte: u8) {
    if !interrupts_program(byte) {
        let _ = TERMINAL_RX.push(byte);
    }
    RX_WAIT.wake_all();
    crate::fd::POLL_WAKE.wake_all();
}

/// Ctrl+C.
const INTERRUPT: u8 = 0x03;

/// If `byte` is Ctrl+C (the console's VINTR, unless ISIG is off) and a
/// foreground program is running, kills it and returns true: the byte is
/// used up. Safe from IRQ context.
fn interrupts_program(byte: u8) -> bool {
    crate::tty::is_interrupt(byte) && crate::process::interrupt_foreground()
}

/// Throws away typed bytes nobody has read yet.
pub fn drain_input() {
    while RX.pop().or_else(|| TERMINAL_RX.pop()).is_some() {}
}

/// Whether typed bytes are waiting to be read (for poll, in raw mode).
pub fn input_available() -> bool {
    !RX.is_empty() || !TERMINAL_RX.is_empty()
}

/// A raw (non-canonical) read of up to `buf.len()` bytes, as `mode`'s
/// VMIN and VTIME say:
/// - VMIN > 0, VTIME 0: waits for VMIN bytes (or a full `buf`).
/// - VMIN 0, VTIME 0: takes what's there, maybe nothing.
/// - VMIN 0, VTIME t: waits up to t tenths of a second for a byte.
/// - VMIN > 0, VTIME t: waits for the first byte, then for VMIN, giving
///   up when none comes for t tenths of a second.
/// `wait` false (O_NONBLOCK) never waits: None if nothing is there. Gives
/// up early, with what it has, once `stop()` is true.
pub fn read_raw(buf: &mut [u8], mode: &crate::tty::Termios, wait: bool, stop: impl Fn() -> bool) -> Option<usize> {
    let mut n = 0;
    // What's already there, whatever VMIN says.
    let take_ready = |buf: &mut [u8], n: &mut usize| {
        while *n < buf.len() {
            let Some(b) = RX.pop().or_else(|| TERMINAL_RX.pop()) else { break };
            raw_byte(buf, n, b, mode);
        }
    };
    take_ready(buf, &mut n);
    if !wait {
        return if n == 0 { None } else { Some(n) };
    }
    let want = mode.min().min(buf.len());
    let gap = mode.time_ms();
    while n < want.max(1) {
        // VMIN 0 with no VTIME: never wait.
        if want == 0 && gap == 0 {
            break;
        }
        // The timer starts at once for VMIN 0, else after the first byte.
        let deadline = (gap > 0 && (want == 0 || n > 0)).then(|| crate::arch::timer::deadline_after_ms(gap));
        let mut byte = None;
        RX_WAIT.wait_until_deadline(deadline, || {
            byte = RX.pop().or_else(|| TERMINAL_RX.pop());
            byte.is_some() || stop()
        });
        let Some(b) = byte else { break };
        raw_byte(buf, &mut n, b, mode);
        take_ready(buf, &mut n);
        if want == 0 {
            break;
        }
    }
    Some(n)
}

/// Adds typed byte `b` to a raw read, translated, echoing it if asked.
fn raw_byte(buf: &mut [u8], n: &mut usize, b: u8, mode: &crate::tty::Termios) {
    LAST_WAS_CR.store(false, Ordering::Relaxed);
    let Some(b) = mode.translate(b) else { return };
    buf[*n] = b;
    *n += 1;
    if mode.echo() {
        match b {
            b'\r' | b'\n' => console_write(b"\n"),
            0x20..=0x7e => console_write(&[b]),
            _ => {}
        }
    }
}

/// Ctrl+D.
const END_OF_INPUT: u8 = 0x04;

/// Set when Ctrl+D is typed on an empty line: the line read ends there,
/// and a program reading the console gets the end of its input.
static GOT_END_OF_INPUT: AtomicBool = AtomicBool::new(false);

/// Whether the last line read ended with Ctrl+D (and forgets it).
pub fn take_end_of_input() -> bool {
    GOT_END_OF_INPUT.swap(false, Ordering::AcqRel)
}

/// Set after a '\r', so a following '\n' (terminals that send CR LF for
/// Enter) doesn't count as a second, empty line.
static LAST_WAS_CR: AtomicBool = AtomicBool::new(false);

pub struct Uart {}

impl Uart {
    /// Reads a line with echo and backspace editing, without the newline.
    /// Escape sequences (arrow keys etc.) are ignored.
    pub fn read_s(&self) -> String {
        self.read_s_unless(|| false).unwrap()
    }

    /// Like `read_s`, but gives up (returning None) once `stop()` is true.
    /// `stop` runs with IRQs masked, like a `WaitQueue` condition.
    pub fn read_s_unless(&self, stop: impl Fn() -> bool) -> Option<String> {
        self.read_line(true, stop)
    }

    /// Reads a line without showing what's typed, for passwords.
    pub fn read_secret(&self) -> String {
        self.read_line(false, || false).unwrap()
    }

    /// `read_secret`, giving up (None) once `stop()` is true.
    pub fn read_secret_unless(&self, stop: impl Fn() -> bool) -> Option<String> {
        self.read_line(false, stop)
    }

    fn read_line(&self, echo: bool, stop: impl Fn() -> bool) -> Option<String> {
        let mut s = String::new();
        loop {
            let b = self.read_b_unless(&stop)?;
            let after_cr = LAST_WAS_CR.swap(b == b'\r', Ordering::Relaxed);
            match b {
                b'\n' if after_cr => {}
                b'\r' | b'\n' => {
                    crate::print!("\n");
                    return Some(s);
                }
                INTERRUPT => {
                    crate::print!("^C\n");
                    return Some(String::new());
                }
                END_OF_INPUT if s.is_empty() => {
                    GOT_END_OF_INPUT.store(true, Ordering::Release);
                    crate::print!("^D\n");
                    return Some(s);
                }
                0x7f | 0x08 => {
                    if s.pop().is_some() && echo {
                        crate::print!("\x08 \x08");
                    }
                }
                0x1b => {
                    // ESC [ <final byte>: skip until the final byte.
                    if self.read_b_unless(&stop)? == b'[' {
                        while !(0x40..=0x7e).contains(&self.read_b_unless(&stop)?) {}
                    }
                }
                0x20..=0x7e => {
                    s.push(b as char);
                    if echo {
                        crate::print!("{}", b as char);
                    }
                }
                _ => {}
            }
        }
    }

    pub fn write_b(&self, byte: u8) {
        unsafe {
            while read_volatile(UART0_FR) & FR_TXFF != 0 { asm!("nop"); }
            write_volatile(UART0_DR, byte as u32);
        }
    }

    pub fn write_s(&self, s: &str) {
        for b in s.bytes() {
            if b == b'\n' { self.write_b(b'\r'); }
            self.write_b(b);
        }
    }

    /// Blocks until a byte arrives from either input source.
    pub fn read_b(&self) -> u8 {
        self.read_b_unless(&|| false).unwrap()
    }

    fn read_b_unless(&self, stop: &impl Fn() -> bool) -> Option<u8> {
        // The kernel's own readers (the shell, the login prompt) leave
        // what's typed to a program that has the console.
        let kernel = crate::process::console().is_none();
        let mut byte = None;
        RX_WAIT.wait_until(|| {
            if kernel && crate::process::foreground_running() {
                return stop();
            }
            byte = RX.pop().or_else(|| TERMINAL_RX.pop());
            byte.is_some() || stop()
        });
        let val = byte?;
        log::trace!("console input byte {:#04x}", val);
        Some(val)
    }
}

impl Write for Uart {
    fn write_str(&mut self, s: &str) -> fmt::Result {
        self.write_s(s);
        crate::ui::console::write(s.as_bytes());
        Ok(())
    }
}

/// Core id of whoever is printing, or NO_OWNER. Keeps lines from different
/// cores from interleaving. Re-entry from the same core (an exception or a
/// preempted task printing while another print is in progress) goes
/// straight through instead of deadlocking.
static CONSOLE_OWNER: AtomicU64 = AtomicU64::new(NO_OWNER);
const NO_OWNER: u64 = u64::MAX;

pub fn _print(args: Arguments) {
    let core = crate::arch::psci::get_core_id();
    let reentrant = CONSOLE_OWNER.load(Ordering::Relaxed) == core;
    if !reentrant {
        while CONSOLE_OWNER.compare_exchange(NO_OWNER, core, Ordering::Acquire, Ordering::Relaxed).is_err() {
            core::hint::spin_loop();
        }
    }
    let mut uart = Uart {};
    let _ = uart.write_fmt(args);
    if !reentrant {
        CONSOLE_OWNER.store(NO_OWNER, Ordering::Release);
    }
}

/// Writes raw bytes to the console (for programs' write syscalls), under
/// the same lock as `println!`.
pub fn console_write(bytes: &[u8]) {
    let core = crate::arch::psci::get_core_id();
    let reentrant = CONSOLE_OWNER.load(Ordering::Relaxed) == core;
    if !reentrant {
        while CONSOLE_OWNER.compare_exchange(NO_OWNER, core, Ordering::Acquire, Ordering::Relaxed).is_err() {
            core::hint::spin_loop();
        }
    }
    let uart = Uart {};
    for &b in bytes {
        if b == b'\n' { uart.write_b(b'\r'); }
        uart.write_b(b);
    }
    crate::ui::console::write(bytes);
    if !reentrant {
        CONSOLE_OWNER.store(NO_OWNER, Ordering::Release);
    }
}

/// Releases the console if this core holds it. For the panic handler: a
/// core that dies mid-print would otherwise lock every other core out.
pub fn force_unlock_console() {
    let core = crate::arch::psci::get_core_id();
    let _ = CONSOLE_OWNER.compare_exchange(core, NO_OWNER, Ordering::Release, Ordering::Relaxed);
}

#[macro_export]
macro_rules! print {
    ($($arg:tt)*) => {
        $crate::drivers::uart::_print(format_args!($($arg)*))
    };
}

#[macro_export]
macro_rules! println {
    () => {
        $crate::print!("\n")
    };
    ($($arg:tt)*) => {
        // One _print call per line, so the line is printed under one lock.
        $crate::drivers::uart::_print(format_args!("{}\n", format_args!($($arg)*)))
    };
}

pub struct UartNonBlocking {}

impl UartNonBlocking {
    pub fn write_b(&self, byte: u8) -> Result<(), &'static str> {
        if unsafe { read_volatile(UART0_FR) & (1 << 5) == 0 } {
            unsafe { write_volatile(UART0_DR, byte as u32) };
            Ok(())
        } else {
            Err("UART busy")
        }
    }
}

pub trait UartDriver {
    fn write_byte(&self, byte: u8) -> Result<(), &'static str>;
}

impl UartDriver for Uart {
    fn write_byte(&self, byte: u8) -> Result<(), &'static str> {
        self.write_b(byte);
        Ok(())
    }
}
impl UartDriver for UartNonBlocking {
    fn write_byte(&self, byte: u8) -> Result<(), &'static str> {
        self.write_b(byte)
    }
}

pub fn write_uart_byte(uart: Box<dyn UartDriver>, byte: u8) -> Result<(), &'static str> {
    uart.write_byte(byte)
}

pub fn write_uart_byte_s<T: UartDriver>(uart: &T, byte: u8) -> Result<(), &'static str> {
    uart.write_byte(byte)
}

#[macro_export]
macro_rules! dbg {
    ($val:expr) => {{
        let tmp = $val;
        crate::println!("[{}:{}:{}] {} = {:?}", file!(), line!(), column!(), stringify!($val), &tmp);
        tmp
    }};
}



#[macro_export]
macro_rules! id_println {
    () => {{
        let core_id: u64;
        unsafe {
            core::arch::asm!(
                "mrs {0}, mpidr_el1",
                out(reg) core_id,
                options(nomem, nostack, preserves_flags)
            );
        }
        $crate::println!("[Core {}]", core_id & 0xff);
    }};

    ($($arg:tt)+) => {{
        let core_id: u64;
        unsafe {
            core::arch::asm!(
                "mrs {0}, mpidr_el1",
                out(reg) core_id,
                options(nomem, nostack, preserves_flags)
            );
        }
        $crate::println!("[Core {}]: {}", core_id & 0xff, format_args!($($arg)+));
    }};
}
