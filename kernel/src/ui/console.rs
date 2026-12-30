//! A copy of everything printed to the console, for the Terminal window to
//! display: a terminal, as programs see it.
//!
//! It's kept as a history of lines (the scrollback). The screen is its
//! last `rows` lines, the Terminal window's size (`set_size`), so a
//! program can address any place on it (ESC [ row ; col H) as on a VT100,
//! and a full-screen program (vi, top) draws as it would on xterm. The
//! alternate screen (ESC [ ? 1049 h) is more lines after the history,
//! dropped when the program leaves it, so the shell's text comes back.
//!
//! Escape codes it follows: cursor movement (A B C D E F G H f d), erasing
//! (J K), insert and delete characters (@ P) and lines (L M), colours and
//! reverse video (m), showing and hiding the cursor (? 25 h/l), the
//! alternate screen (? 1049 / 1047 / 47 h/l), and saving the cursor (ESC 7,
//! ESC 8). Text is UTF-8: each character takes one column (wide ones too).
//!
//! Writers never wait: printing happens from panics and interrupts, so if
//! the buffer is busy the text only goes to the serial port.

use core::sync::atomic::{AtomicU64, Ordering};
use crate::std::lock::irq_mutex::IrqMutex;

pub const COLS: usize = 120;
const ROWS: usize = 256;
/// The size before the Terminal window says (programs on the serial port).
const DEFAULT_SIZE: (usize, usize) = (25, 80);

/// A character's colours and style, as SGR (ESC [ ... m) set them.
pub type Attr = u16;
/// Bits 0-4: the foreground, 0 for the default, else 1 + an ANSI colour (0-15).
pub const ATTR_FG: Attr = 0x1f;
/// Bits 5-9: the background, likewise.
pub const ATTR_BG_SHIFT: u32 = 5;
pub const ATTR_REVERSE: Attr = 1 << 10;
pub const ATTR_BOLD: Attr = 1 << 11;

struct Console {
    lines: [[char; COLS]; ROWS],
    attrs: [[Attr; COLS]; ROWS],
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
    params: [u16; 8],
    n_params: usize,
    /// ESC [ ? ...: a private mode.
    private: bool,
    /// What characters written now look like.
    attr: Attr,
    /// A UTF-8 character being put together: its value so far, and how
    /// many more bytes it needs.
    utf8: (u32, u8),
    /// The screen: the Terminal window's rows and columns.
    rows: usize,
    cols: usize,
    cursor_shown: bool,
    /// Where the main screen was, while the alternate one is up.
    alt: Option<Saved>,
    /// Lines added since the alternate screen came up.
    added: usize,
}

#[derive(Clone, Copy)]
struct Saved {
    current: usize,
    count: usize,
    up: usize,
    col: usize,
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
    /// After ESC ( or ESC ): one byte, the character set (ignored).
    Charset,
}

static CONSOLE: IrqMutex<Console> = IrqMutex::new(Console::new());

/// Bumped on every change, so viewers know when to redraw.
static GENERATION: AtomicU64 = AtomicU64::new(0);

impl Console {
    const fn new() -> Self {
        Console {
            lines: [['\0'; COLS]; ROWS],
            attrs: [[0; COLS]; ROWS],
            lens: [0; ROWS],
            current: 0,
            count: 1,
            up: 0,
            col: 0,
            saved: (0, 0),
            esc: Esc::None,
            params: [0; 8],
            n_params: 0,
            private: false,
            attr: 0,
            utf8: (0, 0),
            rows: DEFAULT_SIZE.0,
            cols: DEFAULT_SIZE.1,
            cursor_shown: true,
            alt: None,
            added: 0,
        }
    }

    /// Ring index of the line `up` lines above the last.
    fn row_at(&self, up: usize) -> usize {
        (self.current + ROWS - up) % ROWS
    }

    /// Ring index of the cursor's line.
    fn row(&self) -> usize {
        self.row_at(self.up)
    }

    /// The screen's rows, as far as the history can hold them.
    fn screen_rows(&self) -> usize {
        self.rows.clamp(1, ROWS - 1)
    }

    /// Columns a line has before it wraps.
    fn width(&self) -> usize {
        self.cols.clamp(1, COLS)
    }

    /// A new, empty last line.
    fn add_line(&mut self) {
        self.current = (self.current + 1) % ROWS;
        self.lens[self.current] = 0;
        self.count = (self.count + 1).min(ROWS);
        self.added += 1;
    }

    fn newline(&mut self) {
        self.col = 0;
        if self.up > 0 {
            self.up -= 1;
        } else {
            self.add_line();
        }
    }

    /// To row `r` (from 0) of the screen: the screen is filled out with
    /// empty lines first if the history is shorter.
    fn goto_row(&mut self, r: usize) {
        let rows = self.screen_rows();
        while self.count < rows {
            self.add_line();
        }
        self.up = rows - 1 - r.min(rows - 1);
    }

    /// Blanks columns `from..to` of the cursor's line.
    fn erase(&mut self, from: usize, to: usize) {
        let row = self.row();
        let len = self.lens[row] as usize;
        if to >= len {
            self.lens[row] = from.min(len) as u8;
        } else if from < to {
            self.lines[row][from..to].fill(' ');
            self.attrs[row][from..to].fill(0);
        }
    }

    /// Copies the line `from` lines up over the one `to` lines up.
    fn copy_line(&mut self, from: usize, to: usize) {
        let (src, dst) = (self.row_at(from), self.row_at(to));
        self.lines[dst] = self.lines[src];
        self.attrs[dst] = self.attrs[src];
        self.lens[dst] = self.lens[src];
    }

    /// The n-th parameter of an escape sequence, or `default` if it's
    /// missing or 0.
    fn param(&self, n: usize, default: usize) -> usize {
        match self.params[n] {
            0 => default,
            v => v as usize,
        }
    }

    /// ESC [ ... m.
    fn sgr(&mut self) {
        let n = (self.n_params + 1).min(self.params.len());
        let mut i = 0;
        while i < n {
            let p = self.params[i] as Attr;
            let bg = ATTR_FG << ATTR_BG_SHIFT;
            match p {
                0 => self.attr = 0,
                1 => self.attr |= ATTR_BOLD,
                7 => self.attr |= ATTR_REVERSE,
                22 => self.attr &= !ATTR_BOLD,
                27 => self.attr &= !ATTR_REVERSE,
                30..=37 => self.attr = (self.attr & !ATTR_FG) | (p - 30 + 1),
                39 => self.attr &= !ATTR_FG,
                40..=47 => self.attr = (self.attr & !bg) | ((p - 40 + 1) << ATTR_BG_SHIFT),
                49 => self.attr &= !bg,
                90..=97 => self.attr = (self.attr & !ATTR_FG) | (p - 90 + 9),
                100..=107 => self.attr = (self.attr & !bg) | ((p - 100 + 9) << ATTR_BG_SHIFT),
                // 256 colours and RGB: the nearest of the 16 isn't worth
                // it; skip their numbers.
                38 | 48 => {
                    i += if self.params.get(i + 1) == Some(&5) { 2 } else { 4 };
                }
                _ => {}
            }
            i += 1;
        }
    }

    /// ESC [ ? n h (`on`) or l.
    fn private_mode(&mut self, on: bool) {
        match self.params[0] {
            25 => self.cursor_shown = on,
            47 | 1047 | 1049 => {
                if on && self.alt.is_none() {
                    self.alt = Some(Saved { current: self.current, count: self.count, up: self.up, col: self.col });
                    self.added = 0;
                    self.add_line();
                    self.count = 1;
                    self.up = 0;
                    self.col = 0;
                } else if !on {
                    if let Some(s) = self.alt.take() {
                        // The alternate screen's lines may have wrapped
                        // round over the oldest of the history.
                        let lost = self.added.saturating_sub(ROWS - s.count);
                        self.current = s.current;
                        self.count = s.count.saturating_sub(lost).max(1);
                        self.up = s.up.min(self.count - 1);
                        self.col = s.col;
                    }
                }
            }
            _ => {}
        }
    }

    /// The final byte of ESC [ ...
    fn csi(&mut self, fin: u8) {
        let n = self.param(0, 1);
        let width = self.width();
        if self.private {
            match fin {
                b'h' => self.private_mode(true),
                b'l' => self.private_mode(false),
                _ => {}
            }
            return;
        }
        match fin {
            b'A' => self.up = (self.up + n).min(self.count - 1),
            b'B' => self.up = self.up.saturating_sub(n),
            b'C' => self.col = (self.col + n).min(width - 1),
            b'D' => self.col = self.col.saturating_sub(n),
            b'E' => (self.up, self.col) = (self.up.saturating_sub(n), 0),
            b'F' => (self.up, self.col) = ((self.up + n).min(self.count - 1), 0),
            b'G' => self.col = (n - 1).min(width - 1),
            b'H' | b'f' => {
                self.goto_row(self.param(0, 1) - 1);
                self.col = (self.param(1, 1) - 1).min(width - 1);
            }
            b'd' => self.goto_row(n - 1),
            b'K' => match self.params[0] {
                0 => self.erase(self.col, COLS),
                1 => self.erase(0, self.col + 1),
                _ => self.erase(0, COLS),
            },
            b'J' => match self.params[0] {
                // Clear the screen: start afresh (on the main screen, the
                // history goes too).
                2 | 3 => {
                    self.add_line();
                    self.count = 1;
                    self.up = 0;
                    self.col = 0;
                }
                // From the screen's top to the cursor.
                1 => {
                    let top = self.screen_rows().min(self.count) - 1;
                    for u in self.up + 1..=top.max(self.up) {
                        let r = self.row_at(u);
                        self.lens[r] = 0;
                    }
                    self.erase(0, self.col + 1);
                }
                // From the cursor to the end: this line's end and every
                // line below.
                _ => {
                    self.erase(self.col, COLS);
                    for u in 0..self.up {
                        let r = self.row_at(u);
                        self.lens[r] = 0;
                    }
                }
            },
            // Insert n lines at the cursor's: the ones below move down,
            // and the screen's last ones go.
            b'L' => {
                let n = n.min(self.up + 1);
                if n <= self.up {
                    for u in 0..=self.up - n {
                        self.copy_line(u + n, u);
                    }
                }
                for u in self.up + 1 - n..=self.up {
                    let r = self.row_at(u);
                    self.lens[r] = 0;
                }
                self.col = 0;
            }
            // Delete n lines from the cursor's: the ones below move up,
            // and empty ones fill the screen's bottom.
            b'M' => {
                let n = n.min(self.up + 1);
                for u in (n..=self.up).rev() {
                    self.copy_line(u - n, u);
                }
                for u in 0..n {
                    let r = self.row_at(u);
                    self.lens[r] = 0;
                }
                self.col = 0;
            }
            b'P' => {
                // Delete n characters: the rest of the line moves left.
                let row = self.row();
                let len = self.lens[row] as usize;
                if self.col < len {
                    let n = n.min(len - self.col);
                    self.lines[row].copy_within(self.col + n..len, self.col);
                    self.attrs[row].copy_within(self.col + n..len, self.col);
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
                    self.attrs[row].copy_within(self.col..self.col + keep, self.col + n);
                    self.lines[row][self.col..self.col + n].fill(' ');
                    self.attrs[row][self.col..self.col + n].fill(0);
                    self.lens[row] = (self.col + n + keep) as u8;
                }
            }
            b'm' => self.sgr(),
            _ => {}
        }
    }

    /// Writes one character cell at the cursor.
    fn put_char(&mut self, c: char) {
        if self.col >= self.width() {
            self.newline();
        }
        let line = self.row();
        // Writing past the line's end (after cursor right): blanks in
        // between.
        let len = self.lens[line] as usize;
        if self.col > len {
            self.lines[line][len..self.col].fill(' ');
            self.attrs[line][len..self.col].fill(0);
        }
        self.lines[line][self.col] = c;
        self.attrs[line][self.col] = self.attr;
        self.col += 1;
        self.lens[line] = self.lens[line].max(self.col as u8);
    }

    fn put(&mut self, byte: u8) {
        // The rest of a UTF-8 character.
        if self.utf8.1 > 0 {
            if byte & 0xc0 == 0x80 {
                self.utf8 = (self.utf8.0 << 6 | (byte & 0x3f) as u32, self.utf8.1 - 1);
                if self.utf8.1 == 0 {
                    self.put_char(char::from_u32(self.utf8.0).unwrap_or('\u{fffd}'));
                }
                return;
            }
            // Cut short: show that, then take this byte afresh.
            self.utf8 = (0, 0);
            self.put_char('\u{fffd}');
        }
        match self.esc {
            Esc::Start => {
                self.esc = Esc::None;
                match byte {
                    b'[' => {
                        self.esc = Esc::Csi;
                        self.params = [0; 8];
                        self.n_params = 0;
                        self.private = false;
                    }
                    b']' => self.esc = Esc::Osc,
                    b'(' | b')' => self.esc = Esc::Charset,
                    b'7' => self.saved = (self.up, self.col),
                    b'8' => (self.up, self.col) = (self.saved.0.min(self.count - 1), self.saved.1),
                    _ => {}
                }
                return;
            }
            Esc::Csi => {
                match byte {
                    b'0'..=b'9' => {
                        let i = self.n_params.min(self.params.len() - 1);
                        self.params[i] = self.params[i].saturating_mul(10).saturating_add((byte - b'0') as u16);
                    }
                    b';' => self.n_params += 1,
                    b'?' => self.private = true,
                    0x40..=0x7e => {
                        self.esc = Esc::None;
                        self.csi(byte);
                    }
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
            Esc::Charset => {
                self.esc = Esc::None;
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
                let to = ((self.col / 8 + 1) * 8).min(self.width());
                while self.col < to {
                    self.put_char(' ');
                }
            }
            0x20..=0x7e => self.put_char(byte as char),
            // A UTF-8 character's first byte.
            0xc2..=0xdf => self.utf8 = ((byte & 0x1f) as u32, 1),
            0xe0..=0xef => self.utf8 = ((byte & 0x0f) as u32, 2),
            0xf0..=0xf4 => self.utf8 = ((byte & 0x07) as u32, 3),
            0x80..=0xff => self.put_char('\u{fffd}'),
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

/// Sets the screen's size (the Terminal window's, in characters). Returns
/// whether it changed, so the foreground program can be told (SIGWINCH).
pub fn set_size(rows: usize, cols: usize) -> bool {
    let mut console = CONSOLE.lock();
    let changed = (console.rows, console.cols) != (rows, cols);
    console.rows = rows;
    console.cols = cols;
    GENERATION.fetch_add(1, Ordering::Relaxed);
    changed
}

/// The screen's (rows, columns), for TIOCGWINSZ.
pub fn size() -> (usize, usize) {
    let console = CONSOLE.lock();
    (console.rows, console.cols)
}

/// What the Terminal window draws.
pub struct Tail {
    /// How many of the lines are valid.
    pub count: usize,
    pub cursor_row: usize,
    pub cursor_col: usize,
    pub cursor_shown: bool,
}

/// Copies the last `out.len()` lines (oldest first) into `out`, with their
/// characters' looks in `attrs` and lengths in `lens`.
pub fn tail(out: &mut [[char; COLS]], attrs: &mut [[Attr; COLS]], lens: &mut [usize]) -> Tail {
    let console = CONSOLE.lock();
    let n = out.len().min(console.count);
    for i in 0..n {
        let line = (console.current + ROWS + 1 - n + i) % ROWS;
        out[i] = console.lines[line];
        attrs[i] = console.attrs[line];
        lens[i] = console.lens[line] as usize;
    }
    // The cursor may be above the last line, or (if it's further up than
    // `out` reaches) off the top.
    Tail {
        count: n,
        cursor_row: (n - 1).saturating_sub(console.up),
        cursor_col: console.col,
        cursor_shown: console.cursor_shown && console.up < n,
    }
}

/// What a fresh console of `rows` x `cols` shows after `bytes`: its lines,
/// and the cursor's line and column. For tests, without touching the real
/// console.
pub fn render_sized(bytes: &[u8], rows: usize, cols: usize) -> (alloc::vec::Vec<alloc::string::String>, usize, usize) {
    // Built on the heap, as it's too big for a stack: zeros, then the
    // fields that aren't.
    let mut c: alloc::boxed::Box<Console> = unsafe {
        let mut b = alloc::boxed::Box::<Console>::new_zeroed();
        let p = b.as_mut_ptr();
        core::ptr::addr_of_mut!((*p).esc).write(Esc::None);
        core::ptr::addr_of_mut!((*p).alt).write(None);
        core::ptr::addr_of_mut!((*p).count).write(1);
        core::ptr::addr_of_mut!((*p).cursor_shown).write(true);
        b.assume_init()
    };
    c.rows = rows;
    c.cols = cols;
    for &b in bytes {
        c.put(b);
    }
    let lines = (0..c.count)
        .map(|i| {
            let line = (c.current + ROWS + 1 - c.count + i) % ROWS;
            c.lines[line][..c.lens[line] as usize].iter().collect::<alloc::string::String>()
        })
        .collect();
    (lines, c.count - 1 - c.up, c.col)
}

/// `render_sized` with the widest lines.
pub fn render(bytes: &[u8]) -> (alloc::vec::Vec<alloc::string::String>, usize, usize) {
    render_sized(bytes, DEFAULT_SIZE.0, COLS)
}
