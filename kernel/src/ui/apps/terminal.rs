//! The Terminal: shows the console and types into the shell.

use alloc::string::String;
use alloc::vec;
use crate::arch::timer;
use crate::drivers::input::Key;
use crate::drivers::uart::feed_input;
use crate::ui::apps::App;
use crate::ui::console::{self, Attr, ATTR_BG_SHIFT, ATTR_BOLD, ATTR_FG, ATTR_REVERSE, COLS};
use crate::ui::gfx::{Rect, Surface, GLYPH_W};

/// Types several bytes at once (a key's escape sequence).
fn feed_all(bytes: &[u8]) {
    bytes.iter().for_each(|&b| feed_input(b));
}

/// Columns and rows when it opens.
const START_COLS: i32 = 96;
const START_ROWS: i32 = 28;
const CELL_W: i32 = GLYPH_W;
const CELL_H: i32 = 16;
const PAD: i32 = 4;
const BG: u32 = 0x00101418;
const FG: u32 = 0x00d8d8d8;
const CURSOR: u32 = 0x0060c060;
/// The 16 ANSI colours: black, red, green, yellow, blue, magenta, cyan,
/// white, then their bright forms.
const PALETTE: [u32; 16] = [
    0x00101418, 0x00d05050, 0x0050b050, 0x00c8a040, 0x005080d8, 0x00b060c0, 0x0040b0b8, 0x00d8d8d8,
    0x00707880, 0x00ff7070, 0x0070e070, 0x00f0d060, 0x0078a8ff, 0x00e088f0, 0x0070e0e8, 0x00ffffff,
];

/// A character's (foreground, background) colours: None for the window's.
fn colours(attr: Attr) -> (u32, Option<u32>) {
    let fg = match (attr & ATTR_FG) as usize {
        0 => None,
        c => Some(c - 1),
    };
    // Bold is the bright form of the first eight.
    let fg = match fg {
        Some(c) if c < 8 && attr & ATTR_BOLD != 0 => Some(c + 8),
        None if attr & ATTR_BOLD != 0 => Some(15),
        c => c,
    };
    let bg = match ((attr >> ATTR_BG_SHIFT) & ATTR_FG) as usize {
        0 => None,
        c => Some(c - 1),
    };
    let fg_rgb = fg.map_or(FG, |c| PALETTE[c]);
    let bg_rgb = bg.map(|c| PALETTE[c]);
    if attr & ATTR_REVERSE != 0 {
        (bg_rgb.unwrap_or(BG), Some(fg_rgb))
    } else {
        (fg_rgb, bg_rgb)
    }
}

pub struct Terminal {
    seen_generation: u64,
    cursor_visible: bool,
    last_blink: u64,
    /// Size of the window's content area.
    w: i32,
    h: i32,
}

impl Terminal {
    pub fn new() -> Self {
        let t = Self {
            seen_generation: u64::MAX,
            cursor_visible: true,
            last_blink: 0,
            w: START_COLS * CELL_W + 2 * PAD,
            h: START_ROWS * CELL_H + 2 * PAD,
        };
        t.tell_size();
        t
    }

    /// Makes the console's screen this window's size; the program in
    /// front hears of a change (SIGWINCH).
    fn tell_size(&self) {
        if console::set_size(self.rows(), self.cols()) {
            crate::process::signal_foreground(crate::process::SIGWINCH);
        }
    }

    /// Columns shown: as many as fit, up to the console's width.
    fn cols(&self) -> usize {
        (((self.w - 2 * PAD) / CELL_W).max(1) as usize).min(COLS)
    }

    fn rows(&self) -> usize {
        ((self.h - 2 * PAD) / CELL_H).max(1) as usize
    }
}

impl App for Terminal {
    fn title(&self) -> String {
        String::from("Terminal")
    }

    fn size(&self) -> (i32, i32) {
        (self.w, self.h)
    }

    fn resizable(&self) -> bool {
        true
    }

    fn min_size(&self) -> (i32, i32) {
        (20 * CELL_W + 2 * PAD, 4 * CELL_H + 2 * PAD)
    }

    fn resize(&mut self, w: i32, h: i32) {
        self.w = w;
        self.h = h;
        self.tell_size();
    }

    fn draw(&mut self, surface: &mut Surface) {
        let (cols, rows) = (self.cols(), self.rows());
        let mut lines = vec![[0u8; COLS]; rows];
        let mut attrs = vec![[0 as Attr; COLS]; rows];
        let mut lens = vec![0usize; rows];
        let tail = console::tail(&mut lines, &mut attrs, &mut lens);
        self.seen_generation = console::generation();
        surface.fill(BG);
        for row in 0..tail.count {
            let y = PAD + row as i32 * CELL_H;
            for (col, &b) in lines[row][..lens[row].min(cols)].iter().enumerate() {
                let x = PAD + col as i32 * CELL_W;
                let (fg, bg) = colours(attrs[row][col]);
                if let Some(bg) = bg {
                    surface.fill_rect(Rect::new(x, y, CELL_W, CELL_H), bg);
                }
                if b != b' ' {
                    surface.draw_char(x, y, b as char, fg, 1, 2);
                }
            }
        }
        if self.cursor_visible && tail.cursor_shown && tail.cursor_col < cols {
            let x = PAD + tail.cursor_col as i32 * CELL_W;
            let y = PAD + tail.cursor_row as i32 * CELL_H;
            surface.fill_rect(Rect::new(x, y + CELL_H - 3, CELL_W, 2), CURSOR);
        }
    }

    fn on_key(&mut self, key: Key, ctrl: bool) -> bool {
        match key {
            // Ctrl+letter is the letter's control code: Ctrl+C is 0x03.
            Key::Char(c) if ctrl && c.is_ascii_alphabetic() => feed_input(c.to_ascii_lowercase() as u8 - b'a' + 1),
            Key::Char(c) => feed_input(c as u8),
            Key::Enter => feed_input(b'\r'),
            Key::Backspace => feed_input(0x7f),
            Key::Tab => feed_input(b'\t'),
            // What a VT100 sends, for programs reading raw (a line
            // being typed skips them). A lone ESC would eat the next key
            // there, so it's only sent raw.
            Key::Escape if !crate::tty::canonical() => feed_input(0x1b),
            Key::Up => feed_all(b"\x1b[A"),
            Key::Down => feed_all(b"\x1b[B"),
            Key::Right => feed_all(b"\x1b[C"),
            Key::Left => feed_all(b"\x1b[D"),
            Key::Home => feed_all(b"\x1b[H"),
            Key::End => feed_all(b"\x1b[F"),
            Key::PageUp => feed_all(b"\x1b[5~"),
            Key::PageDown => feed_all(b"\x1b[6~"),
            Key::Delete => feed_all(b"\x1b[3~"),
            _ => {}
        }
        false
    }

    fn tick(&mut self) -> bool {
        let now = timer::uptime_ms();
        let mut changed = console::generation() != self.seen_generation;
        if now - self.last_blink >= 500 {
            self.last_blink = now;
            self.cursor_visible = !self.cursor_visible;
            changed = true;
        }
        changed
    }
}
