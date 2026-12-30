//! The Terminal: shows the console and types into the shell.
//!
//! Dragging selects text; Ctrl+Shift+C (or Cmd+C) copies it, and
//! Ctrl+Shift+V (Cmd+V) or the middle button pastes, as if typed. Plain
//! Ctrl+C stays ^C.

use alloc::string::String;
use alloc::vec;
use crate::arch::timer;
use crate::drivers::input::{Key, MouseButton};
use crate::drivers::uart::feed_input;
use crate::ui::apps::{App, MouseEvent};
use crate::ui::console::{self, Attr, ATTR_BG_SHIFT, ATTR_BOLD, ATTR_FG, ATTR_REVERSE, COLS};
use crate::ui::font::{self, Face};
use crate::ui::gfx::{Rect, Surface, GLYPH_W};

/// Types several bytes at once (a key's escape sequence).
fn feed_all(bytes: &[u8]) {
    bytes.iter().for_each(|&b| feed_input(b));
}

/// Columns and rows when it opens.
const START_COLS: i32 = 96;
const START_ROWS: i32 = 28;
const PAD: i32 = 4;
const BG: u32 = 0x00101418;
const FG: u32 = 0x00d8d8d8;
const CURSOR: u32 = 0x0060c060;
/// Selected text: white on blue.
const SELECTED_BG: u32 = 0x00305a90;
const SELECTED_FG: u32 = 0x00ffffff;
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

/// A character cell: its width and height, the font's pixel size, and
/// where the baseline is from the cell's top. The classic font's is 8x16.
#[derive(Clone, Copy, PartialEq, Eq)]
struct Cell {
    w: i32,
    h: i32,
    px: u16,
    baseline: i32,
}

const CLASSIC_CELL: Cell = Cell { w: GLYPH_W, h: 16, px: 0, baseline: 0 };

/// The cell the Terminal font (`font.mono`, at `font.terminal_size`) takes.
fn cell() -> Cell {
    if !font::active(Face::Mono) {
        return CLASSIC_CELL;
    }
    let px: u16 = crate::settings::get("font.terminal_size").parse().unwrap_or(13);
    let (Some(w), Some((ascent, descent))) = (font::advance(Face::Mono, px), font::line_metrics(Face::Mono, px)) else {
        return CLASSIC_CELL;
    };
    // A little room between lines, as the classic font has.
    let h = ascent + descent + 1;
    Cell { w: w.max(1), h, px, baseline: ascent }
}

pub struct Terminal {
    seen_generation: u64,
    /// The cell size the window's columns and rows were worked out for.
    cell: Cell,
    cursor_visible: bool,
    last_blink: u64,
    /// Size of the window's content area.
    w: i32,
    h: i32,
    /// Selected text, from where the drag started to where it is now, as
    /// (row, column) on the screen; and whether the button is still down.
    selection: Option<((usize, usize), (usize, usize))>,
    selecting: bool,
}

impl Terminal {
    pub fn new() -> Self {
        let cell = cell();
        let t = Self {
            seen_generation: u64::MAX,
            cell,
            cursor_visible: true,
            last_blink: 0,
            w: START_COLS * cell.w + 2 * PAD,
            h: START_ROWS * cell.h + 2 * PAD,
            selection: None,
            selecting: false,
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
        (((self.w - 2 * PAD) / self.cell.w).max(1) as usize).min(COLS)
    }

    fn rows(&self) -> usize {
        ((self.h - 2 * PAD) / self.cell.h).max(1) as usize
    }

    /// The (row, column) of the cell under (x, y), kept on the screen.
    fn cell_at(&self, x: i32, y: i32) -> (usize, usize) {
        let col = ((x - PAD).max(0) / self.cell.w) as usize;
        let row = ((y - PAD).max(0) / self.cell.h) as usize;
        (row.min(self.rows() - 1), col.min(self.cols()))
    }

    /// The selection's first and last cells, in reading order.
    fn selected_range(&self) -> Option<((usize, usize), (usize, usize))> {
        let (a, b) = self.selection?;
        Some(if a <= b { (a, b) } else { (b, a) })
    }

    fn is_selected(&self, row: usize, col: usize) -> bool {
        self.selected_range().is_some_and(|(from, to)| (row, col) >= from && (row, col) <= to)
    }

    /// The screen's lines as the Terminal shows them.
    fn screen(&self) -> (alloc::vec::Vec<[char; COLS]>, alloc::vec::Vec<usize>, usize) {
        let rows = self.rows();
        let mut lines = vec![['\0'; COLS]; rows];
        let mut attrs = vec![[0 as Attr; COLS]; rows];
        let mut lens = vec![0usize; rows];
        let tail = console::tail(&mut lines, &mut attrs, &mut lens);
        (lines, lens, tail.count)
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
        (20 * self.cell.w + 2 * PAD, 4 * self.cell.h + 2 * PAD)
    }

    fn resize(&mut self, w: i32, h: i32) {
        self.w = w;
        self.h = h;
        self.tell_size();
    }

    fn draw(&mut self, surface: &mut Surface) {
        // The font or its size changed: as many columns and rows as now fit.
        let now = cell();
        if now != self.cell {
            self.cell = now;
            self.tell_size();
        }
        let Cell { w: cell_w, h: cell_h, px, baseline } = self.cell;
        let (cols, rows) = (self.cols(), self.rows());
        let mut lines = vec![['\0'; COLS]; rows];
        let mut attrs = vec![[0 as Attr; COLS]; rows];
        let mut lens = vec![0usize; rows];
        let tail = console::tail(&mut lines, &mut attrs, &mut lens);
        self.seen_generation = console::generation();
        surface.fill(BG);
        for row in 0..tail.count {
            let y = PAD + row as i32 * cell_h;
            for (col, &c) in lines[row][..lens[row].min(cols)].iter().enumerate() {
                let x = PAD + col as i32 * cell_w;
                let (fg, bg) = colours(attrs[row][col]);
                let (fg, bg) = if self.is_selected(row, col) { (SELECTED_FG, Some(SELECTED_BG)) } else { (fg, bg) };
                if let Some(bg) = bg {
                    surface.fill_rect(Rect::new(x, y, cell_w, cell_h), bg);
                }
                if c == ' ' || c == '\0' {
                    continue;
                }
                if px == 0 || !font::draw_cell(surface, Face::Mono, x, y + baseline, cell_w, c, fg, px) {
                    surface.draw_char(x, y, if c.is_ascii() { c } else { '?' }, fg, 1, 2);
                }
            }
        }
        if self.cursor_visible && tail.cursor_shown && tail.cursor_col < cols {
            let x = PAD + tail.cursor_col as i32 * cell_w;
            let y = PAD + tail.cursor_row as i32 * cell_h;
            surface.fill_rect(Rect::new(x, y + cell_h - 3, cell_w, 2), CURSOR);
        }
    }

    fn on_key(&mut self, key: Key, ctrl: bool) -> bool {
        // Typing ends a selection (but not the Ctrl and Shift of Ctrl+Shift+C).
        let modifier = matches!(key, Key::Shift | Key::Ctrl | Key::Alt | Key::Meta | Key::CapsLock);
        let had_selection = !modifier && self.selection.take().is_some();
        match key {
            // Ctrl+Shift+letter is the desktop's (copy, paste), not a
            // control code.
            Key::Char(c) if ctrl && c.is_ascii_uppercase() => {}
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
        had_selection
    }

    fn on_mouse(&mut self, event: MouseEvent) -> bool {
        match event {
            MouseEvent::Down { x, y, button: MouseButton::Left } => {
                let at = self.cell_at(x, y);
                self.selection = Some((at, at));
                self.selecting = true;
                true
            }
            MouseEvent::Move { x, y, dragging: true } if self.selecting => {
                let at = self.cell_at(x, y);
                match &mut self.selection {
                    Some((_, end)) if *end != at => {
                        *end = at;
                        true
                    }
                    _ => false,
                }
            }
            MouseEvent::Up { button: MouseButton::Left, .. } if self.selecting => {
                self.selecting = false;
                // A click without a drag selects nothing.
                if matches!(self.selection, Some((a, b)) if a == b) {
                    self.selection = None;
                }
                true
            }
            MouseEvent::Down { button: MouseButton::Middle, .. } => {
                let text = crate::ui::window::clipboard();
                self.paste(&text)
            }
            _ => false,
        }
    }

    fn copy(&mut self) -> Option<String> {
        let (from, to) = self.selected_range()?;
        let (lines, lens, count) = self.screen();
        let mut text = String::new();
        for row in from.0..=to.0.min(count.saturating_sub(1)) {
            let len = lens[row].min(COLS);
            let start = if row == from.0 { from.1.min(len) } else { 0 };
            let end = if row == to.0 { (to.1 + 1).min(len) } else { len };
            let line: String = lines[row][start..end.max(start)].iter().map(|&c| if c == '\0' { ' ' } else { c }).collect();
            text += line.trim_end();
            if row != to.0 {
                text.push('\n');
            }
        }
        (!text.is_empty()).then_some(text)
    }

    fn paste(&mut self, text: &str) -> bool {
        // As if typed: Enter is \r, and \r\n is one Enter.
        let mut last = '\0';
        for c in text.chars() {
            match c {
                '\n' if last == '\r' => {}
                '\n' | '\r' => feed_input(b'\r'),
                c => {
                    let mut buf = [0u8; 4];
                    feed_all(c.encode_utf8(&mut buf).as_bytes());
                }
            }
            last = c;
        }
        true
    }

    fn ctrl_clipboard(&self) -> bool {
        false
    }

    fn tick(&mut self) -> bool {
        let now = timer::uptime_ms();
        let mut changed = console::generation() != self.seen_generation;
        // New output moves the text: the selection would cover something else.
        if changed && !self.selecting {
            self.selection = None;
        }
        if now - self.last_blink >= 500 {
            self.last_blink = now;
            self.cursor_visible = !self.cursor_visible;
            changed = true;
        }
        changed
    }
}
