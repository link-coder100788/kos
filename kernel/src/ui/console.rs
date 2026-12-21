//! A copy of everything printed to the console, kept as lines of text for
//! the Terminal window to display.
//!
//! Writers never wait: printing happens from panics and interrupts, so if
//! the buffer is busy the text only goes to the serial port.

use core::sync::atomic::{AtomicU64, Ordering};
use crate::std::lock::irq_mutex::IrqMutex;

pub const COLS: usize = 120;
const ROWS: usize = 256;

struct Console {
    lines: [[u8; COLS]; ROWS],
    lens: [u8; ROWS],
    /// Ring index of the last line.
    current: usize,
    /// Lines written so far, capped at ROWS.
    count: usize,
    /// How many lines above the last one the cursor is (cursor up moves
    /// into lines already written).
    up: usize,
    col: usize,
    /// Cursor saved by ESC 7, as (up, col).
    saved: (usize, usize),
    esc: Esc,
    params: [u16; 4],
    n_params: usize,
}

/// Where an escape sequence being printed has got to.
#[derive(Clone, Copy, PartialEq, Eq)]
enum Esc {
    None,
    /// After ESC.
    Start,
    /// After ESC [: parameters until the final byte.
    Csi,
    /// After ESC ]: until BEL or ESC \.
    Osc,
}

static CONSOLE: IrqMutex<Console> = IrqMutex::new(Console {
    lines: [[0; COLS]; ROWS],
    lens: [0; ROWS],
    current: 0,
    count: 1,
    up: 0,
    col: 0,
    saved: (0, 0),
    esc: Esc::None,
    params: [0; 4],
    n_params: 0,
});

/// Bumped on every change, so viewers know when to redraw.
static GENERATION: AtomicU64 = AtomicU64::new(0);

impl Console {
    /// Ring index of the cursor's line.
    fn row(&self) -> usize {
        (self.current + ROWS - self.up) % ROWS
    }

    fn newline(&mut self) {
        self.col = 0;
        if self.up > 0 {
            self.up -= 1;
            return;
        }
        self.current = (self.current + 1) % ROWS;
        self.lens[self.current] = 0;
        self.count = (self.count + 1).min(ROWS);
    }

    /// Blanks columns `from..to` of the cursor's line.
    fn erase(&mut self, from: usize, to: usize) {
        let row = self.row();
        let len = self.lens[row] as usize;
        if to >= len {
            self.lens[row] = from.min(len) as u8;
        } else {
            self.lines[row][from..to].fill(b' ');
        }
    }

    /// The n-th parameter of an escape sequence, or `default` if it's
    /// missing or 0.
    fn param(&self, n: usize, default: usize) -> usize {
        match self.params[n] {
            0 => default,
            v => v as usize,
        }
    }

    /// The final byte of ESC [ ...: the ANSI codes terminfo.c's "kos"
    /// describes. Anything else (colours, modes) is ignored.
    fn csi(&mut self, fin: u8) {
        let n = self.param(0, 1);
        match fin {
            b'A' => self.up = (self.up + n).min(self.count - 1),
            b'B' => self.up = self.up.saturating_sub(n),
            b'C' => self.col = (self.col + n).min(COLS - 1),
            b'D' => self.col = self.col.saturating_sub(n),
            b'G' => self.col = (n - 1).min(COLS - 1),
            // Row and column: the screen's top is unknown in a scrolling
            // history, so only the column counts.
            b'H' | b'f' => self.col = (self.param(1, 1) - 1).min(COLS - 1),
            b'K' => match self.params[0] {
                0 => self.erase(self.col, COLS),
                1 => self.erase(0, self.col + 1),
                _ => self.erase(0, COLS),
            },
            b'J' => match self.params[0] {
                // Clear the screen: start afresh.
                2 | 3 => {
                    self.current = (self.current + 1) % ROWS;
                    self.lens[self.current] = 0;
                    self.count = 1;
                    self.up = 0;
                    self.col = 0;
                }
                // From the cursor down: this line's end and every line after.
                _ => {
                    self.erase(self.col, COLS);
                    self.current = self.row();
                    self.count -= self.up;
                    self.up = 0;
                }
            },
            b'P' => {
                // Delete n characters: the rest of the line moves left.
                let row = self.row();
                let len = self.lens[row] as usize;
                if self.col < len {
                    let n = n.min(len - self.col);
                    self.lines[row].copy_within(self.col + n..len, self.col);
                    self.lens[row] = (len - n) as u8;
                }
            }
            b'@' => {
                // Insert n blanks: the rest of the line moves right.
                let row = self.row();
                let len = self.lens[row] as usize;
                if self.col < len {
                    let n = n.min(COLS - self.col);
                    let keep = (len + n).min(COLS) - self.col - n;
                    self.lines[row].copy_within(self.col..self.col + keep, self.col + n);
                    self.lines[row][self.col..self.col + n].fill(b' ');
                    self.lens[row] = (self.col + n + keep) as u8;
                }
            }
            _ => {}
        }
    }

    fn put(&mut self, byte: u8) {
        match self.esc {
            Esc::Start => {
                self.esc = Esc::None;
                match byte {
                    b'[' => {
                        self.esc = Esc::Csi;
                        self.params = [0; 4];
                        self.n_params = 0;
                    }
                    b']' => self.esc = Esc::Osc,
                    b'7' => self.saved = (self.up, self.col),
                    b'8' => (self.up, self.col) = (self.saved.0.min(self.count - 1), self.saved.1),
                    _ => {}
                }
                return;
            }
            Esc::Csi => {
                match byte {
                    b'0'..=b'9' => {
                        let i = self.n_params.min(3);
                        self.params[i] = self.params[i].saturating_mul(10).saturating_add((byte - b'0') as u16);
                    }
                    b';' => self.n_params += 1,
                    0x40..=0x7e => {
                        self.esc = Esc::None;
                        self.csi(byte);
                    }
                    // '?' and the like: private modes, ignored with the rest.
                    _ => {}
                }
                return;
            }
            Esc::Osc => {
                match byte {
                    0x07 => self.esc = Esc::None,
                    0x1b => self.esc = Esc::Start,
                    _ => {}
                }
                return;
            }
            Esc::None => {}
        }
        match byte {
            0x1b => self.esc = Esc::Start,
            b'\n' => self.newline(),
            b'\r' => self.col = 0,
            0x07 => crate::sound::ui_beep(),
            0x08 => self.col = self.col.saturating_sub(1),
            b'\t' => {
                for _ in 0..(8 - self.col % 8) {
                    self.put(b' ');
                }
            }
            0x20..=0x7e => {
                if self.col == COLS {
                    self.newline();
                }
                let line = self.row();
                // Writing past the line's end (after cursor right): blanks
                // in between.
                let len = self.lens[line] as usize;
                if self.col > len {
                    self.lines[line][len..self.col].fill(b' ');
                }
                self.lines[line][self.col] = byte;
                self.col += 1;
                self.lens[line] = self.lens[line].max(self.col as u8);
            }
            _ => {}
        }
    }
}

pub fn write(bytes: &[u8]) {
    if let Some(mut console) = CONSOLE.try_lock() {
        for &b in bytes {
            console.put(b);
        }
        GENERATION.fetch_add(1, Ordering::Relaxed);
    }
}

pub fn generation() -> u64 {
    GENERATION.load(Ordering::Relaxed)
}

/// Copies the last `out.len()` lines (oldest first) into `out`; returns
/// how many are valid, the row of the cursor and its column.
pub fn tail(out: &mut [[u8; COLS]], lens: &mut [usize]) -> (usize, usize, usize) {
    let console = CONSOLE.lock();
    let n = out.len().min(console.count);
    for i in 0..n {
        let line = (console.current + ROWS + 1 - n + i) % ROWS;
        out[i] = console.lines[line];
        lens[i] = console.lens[line] as usize;
    }
    // The cursor may be above the last line, or (if it's further up than
    // `out` reaches) off the top.
    (n, (n - 1).saturating_sub(console.up), console.col)
}

/// What a fresh console shows after `bytes`: its lines, and the cursor's
/// line and column. For tests, without touching the real console.
pub fn render(bytes: &[u8]) -> (alloc::vec::Vec<alloc::string::String>, usize, usize) {
    // Zeros are a valid empty console (Esc::None is 0) once count is 1;
    // built on the heap, as it's too big for a stack.
    let mut c: alloc::boxed::Box<Console> = unsafe { alloc::boxed::Box::new_zeroed().assume_init() };
    c.count = 1;
    for &b in bytes {
        c.put(b);
    }
    let lines = (0..c.count)
        .map(|i| {
            let line = (c.current + ROWS + 1 - c.count + i) % ROWS;
            alloc::string::String::from_utf8_lossy(&c.lines[line][..c.lens[line] as usize]).into_owned()
        })
        .collect();
    (lines, c.count - 1 - c.up, c.col)
}
