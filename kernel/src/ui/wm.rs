//! The compositor and window manager.
//!
//! Draws the desktop, windows (back to front) and taskbar into a back
//! buffer, then copies just the changed region ("damage") to the screen.
//! The mouse cursor is drawn straight onto the screen on top of that, so
//! moving it only costs a couple of small copies.
//!
//! Keyboard shortcuts it keeps for itself: Alt+Tab (or Cmd+Tab) switches
//! windows, most recently used first (Shift goes back; letting go of Alt
//! picks one); Alt+F4 closes the focused window and Cmd+M minimizes it;
//! Ctrl+C / Ctrl+V (Ctrl+Shift or Cmd in the Terminal) copy and paste
//! through the apps' `copy` and `paste`.

use alloc::boxed::Box;
use alloc::collections::VecDeque;
use alloc::format;
use alloc::string::String;
use alloc::vec::Vec;
use crate::arch::timer;
use crate::drivers::input::{InputEvent, Key, MouseButton};
use crate::drivers::display;
use crate::ui::apps::{self, App, MouseEvent};
use crate::ui::gfx::{fit_text, rgb, text_width, text_width_sized, Rect, Surface};
use crate::ui::notify::{self, Notification};
use crate::ui::window::{Request, WindowId};

const TITLE_H: i32 = 24;
const BORDER: i32 = 1;
const CLOSE_SIZE: i32 = 16;
const TASKBAR_H: i32 = 32;
const TASK_BUTTON_W: i32 = 150;
/// How far from a resizable window's edge the mouse can grab it, either
/// side of the border.
const GRAB: i32 = 4;
/// Along an edge, this close to a corner grabs the corner.
const CORNER: i32 = 14;
const MENU_ITEM_H: i32 = 30;
/// The Alt+Tab switcher: its width and each window's row.
const SWITCHER_W: i32 = 380;
const SWITCHER_ROW_H: i32 = 30;
/// Linux's key code for F4 (`Key::Other`).
const KEY_F4: u16 = 62;
/// Notification pop-ups ("toasts"): their width, how many show at once,
/// and how long one stays (an urgent one stays until clicked).
const TOAST_W: i32 = 320;
const TOASTS_MAX: usize = 4;
const TOAST_MS: u64 = 6000;
/// Lines of a notification's text a toast shows.
const TOAST_LINES: usize = 3;
/// Notifications the list behind the bell keeps.
const NOTES_MAX: usize = 30;
const PANEL_W: i32 = 360;
const PANEL_ROW_H: i32 = 58;

// The screen's size follows the display's mode (see `Wm::apply_settings`).
fn screen_w() -> i32 { display::width() as i32 }
fn screen_h() -> i32 { display::height() as i32 }
fn screen() -> Rect { Rect::new(0, 0, screen_w(), screen_h()) }
fn taskbar() -> Rect { Rect::new(0, screen_h() - TASKBAR_H, screen_w(), TASKBAR_H) }
fn start_button() -> Rect { Rect::new(4, screen_h() - TASKBAR_H + 4, 64, TASKBAR_H - 8) }
/// Where maximized windows go.
fn work_area() -> Rect { Rect::new(0, 0, screen_w(), screen_h() - TASKBAR_H) }
const MENU_W: i32 = 170;

const TITLE_FOCUSED: (u32, u32) = (rgb(0x4a, 0x84, 0xc4), rgb(0x2c, 0x5a, 0x92));
const TITLE_UNFOCUSED: (u32, u32) = (rgb(0x7a, 0x7f, 0x8a), rgb(0x5c, 0x61, 0x6b));

/// Entries in the KOS menu: the app each opens, or None to perform an action without a window (matches by name).
const MENU: [(&str, Option<fn() -> Box<dyn App>>); 12] = [
    ("Run", Some(|| Box::new(apps::run::Run::new()))),
    ("Terminal", Some(|| Box::new(apps::terminal::Terminal::new()))),
    ("Browser", Some(|| Box::new(apps::browser::Browser::new()))),
    ("Programs", Some(|| Box::new(apps::programs::Programs::new()))),
    ("Task Manager", Some(|| Box::new(apps::taskmgr::TaskManager::new()))),
    ("Paint", Some(|| Box::new(apps::paint::Paint::new()))),
    ("K-AI", Some(|| Box::new(apps::kai::KAI::new()))),
    ("Settings", Some(|| Box::new(apps::settings::Settings::new()))),
    ("About KOS", Some(|| Box::new(apps::about::About::new()))),
    ("Log out", None),
    ("Reboot", None),
    ("Power off", None),
];

/// Opens the KOS menu's window called `name` (any case; spaces and dashes
/// don't matter, so "task manager" and "kai" work), and returns its name.
pub fn open_menu_app(name: &str) -> Option<&'static str> {
    let squeeze = |s: &str| -> String { s.chars().filter(|c| !c.is_whitespace() && *c != '-').collect::<String>().to_ascii_lowercase() };
    let want = squeeze(name);
    match MENU.iter().find(|(label, _)| squeeze(label) == want) {
        Some((label, Some(open))) => {
            crate::ui::window::open_app(open());
            Some(*label)
        }
        _ => None,
    }
}

/// Edges of a window being resized, as bits.
const LEFT: u8 = 1;
const RIGHT: u8 = 2;
const TOP: u8 = 4;
const BOTTOM: u8 = 8;

// 12x19 arrow: 'X' outline, '.' fill.
const CURSOR: [&[u8; 12]; 19] = [
    b"X           ", b"XX          ", b"X.X         ", b"X..X        ", b"X...X       ",
    b"X....X      ", b"X.....X     ", b"X......X    ", b"X.......X   ", b"X........X  ",
    b"X.........X ", b"X......XXXXX", b"X...X..X    ", b"X..XX..X    ", b"X.X  X..X   ",
    b"XX   X..X   ", b"X     X..X  ", b"      X..X  ", b"       XX   ",
];
const CURSOR_W: i32 = 12;
const CURSOR_H: i32 = 19;

// A 15x7 double arrow, for resizing sideways; turned on its side for up and
// down.
const RESIZE_CURSOR: [&[u8; 15]; 7] = [
    b"   XX     XX   ", b"  X.X     X.X  ", b" X..XXXXXXX..X ", b"X.............X",
    b" X..XXXXXXX..X ", b"  X.X     X.X  ", b"   XX     XX   ",
];
// An 11x11 diagonal double arrow, top left to bottom right; mirrored for
// the other diagonal.
const DIAGONAL_CURSOR: [&[u8; 11]; 11] = [
    b"XXXXX      ", b"X...X      ", b"X..X       ", b"X.X.X      ", b"XX X.X     ", b"    X.X    ",
    b"     X.X XX", b"      X.X.X", b"       X..X", b"      X...X", b"      XXXXX",
];

/// The mouse pointer's shape.
#[derive(Clone, Copy, PartialEq, Eq)]
enum Pointer {
    Arrow,
    /// Over (or dragging) these edges of a window.
    Resize(u8),
}

impl Pointer {
    /// Width and height, and where the hot spot is inside it.
    fn layout(self) -> (i32, i32, i32, i32) {
        match self {
            Pointer::Arrow => (CURSOR_W, CURSOR_H, 0, 0),
            Pointer::Resize(edges) if edges & (TOP | BOTTOM) == 0 => (15, 7, 7, 3),
            Pointer::Resize(edges) if edges & (LEFT | RIGHT) == 0 => (7, 15, 3, 7),
            Pointer::Resize(_) => (11, 11, 5, 5),
        }
    }

    /// The pixel at (col, row): b'X' outline, b'.' fill, b' ' none.
    fn pixel(self, col: usize, row: usize) -> u8 {
        match self {
            Pointer::Arrow => CURSOR[row][col],
            Pointer::Resize(edges) if edges & (TOP | BOTTOM) == 0 => RESIZE_CURSOR[row][col],
            Pointer::Resize(edges) if edges & (LEFT | RIGHT) == 0 => RESIZE_CURSOR[col][row],
            // Top left or bottom right: as drawn; the other corners mirror.
            Pointer::Resize(edges) if (edges & LEFT != 0) == (edges & TOP != 0) => DIAGONAL_CURSOR[row][col],
            Pointer::Resize(_) => DIAGONAL_CURSOR[row][10 - col],
        }
    }

    /// The screen rectangle it covers with its hot spot at `at`.
    fn rect(self, at: (i32, i32)) -> Rect {
        let (w, h, hx, hy) = self.layout();
        Rect::new(at.0 - hx, at.1 - hy, w, h)
    }
}

struct Window {
    id: WindowId,
    title: String,
    /// Top-left of the frame (border included).
    x: i32,
    y: i32,
    surface: Surface,
    app: Box<dyn App>,
    /// Rolled up to just its title bar.
    shaded: bool,
    /// The app lets the user resize the window.
    resizable: bool,
    /// While maximized: the frame to go back to.
    restore: Option<Rect>,
    /// Hidden, with just its taskbar button left.
    minimized: bool,
}

impl Window {
    fn frame(&self) -> Rect {
        Rect::new(self.x, self.y, self.surface.width + 2 * BORDER, self.content_height() + TITLE_H + 2 * BORDER)
    }

    /// Empty (zero height) while the window is shaded.
    fn content(&self) -> Rect {
        Rect::new(self.x + BORDER, self.y + BORDER + TITLE_H, self.surface.width, self.content_height())
    }

    fn content_height(&self) -> i32 {
        if self.shaded { 0 } else { self.surface.height }
    }

    fn title_bar(&self) -> Rect {
        Rect::new(self.x + BORDER, self.y + BORDER, self.surface.width, TITLE_H)
    }

    fn close_box(&self) -> Rect {
        let bar = self.title_bar();
        Rect::new(bar.right() - CLOSE_SIZE - 4, bar.y + (TITLE_H - CLOSE_SIZE) / 2, CLOSE_SIZE, CLOSE_SIZE)
    }

    /// The button that maximizes the window and back (resizable ones only).
    fn maximize_box(&self) -> Rect {
        self.close_box().offset(-CLOSE_SIZE - 4, 0)
    }

    /// The button that hides the window, leaving its taskbar button.
    fn minimize_box(&self) -> Rect {
        let buttons = if self.resizable { 2 } else { 1 };
        self.close_box().offset(-(CLOSE_SIZE + 4) * buttons, 0)
    }

    /// The button that rolls the window up to its title bar and back.
    fn shade_box(&self) -> Rect {
        let buttons = if self.resizable { 3 } else { 2 };
        self.close_box().offset(-(CLOSE_SIZE + 4) * buttons, 0)
    }

    /// How many buttons its title bar has.
    fn buttons(&self) -> i32 {
        if self.resizable { 4 } else { 3 }
    }

    /// Which edges (if any) of the window's frame (x, y) is close enough to
    /// grab, near a corner counting as both of its edges.
    fn edges_at(&self, x: i32, y: i32) -> u8 {
        if !self.resizable || self.shaded || self.restore.is_some() {
            return 0;
        }
        let f = self.frame();
        let near = |a: i32, edge: i32| (a - edge).abs() <= GRAB;
        let inside_x = x >= f.x - GRAB && x < f.right() + GRAB;
        let inside_y = y >= f.y - GRAB && y < f.bottom() + GRAB;
        let mut edges = 0;
        if inside_y && near(x, f.x) { edges |= LEFT; }
        if inside_y && near(x, f.right() - 1) { edges |= RIGHT; }
        if inside_x && near(y, f.y) { edges |= TOP; }
        if inside_x && near(y, f.bottom() - 1) { edges |= BOTTOM; }
        if edges & (TOP | BOTTOM) != 0 {
            if x < f.x + CORNER { edges |= LEFT; } else if x >= f.right() - CORNER { edges |= RIGHT; }
        }
        if edges & (LEFT | RIGHT) != 0 {
            if y < f.y + CORNER { edges |= TOP; } else if y >= f.bottom() - CORNER { edges |= BOTTOM; }
        }
        edges
    }

    /// Smallest frame size, from the app's smallest content size.
    fn min_frame(&self) -> (i32, i32) {
        let (w, h) = self.app.min_size();
        // Room for the title and its buttons, whatever the app says.
        (w.max(5 * (CLOSE_SIZE + 4) + 60) + 2 * BORDER, h.max(0) + TITLE_H + 2 * BORDER)
    }

    fn redraw_content(&mut self) {
        self.app.draw(&mut self.surface);
    }
}

pub struct Wm {
    back: Surface,
    background: Surface,
    /// Back to front: the last window is on top.
    windows: Vec<Window>,
    /// Window ids in the order they were opened, for the taskbar.
    taskbar: Vec<WindowId>,
    focused: Option<WindowId>,
    damage: Rect,
    cursor: (i32, i32),
    pointer: Pointer,
    /// Where the cursor currently is on screen, and its shape, if drawn.
    cursor_drawn: Option<((i32, i32), Pointer)>,
    /// Window being moved, and the grab point relative to its corner.
    dragging: Option<(WindowId, i32, i32)>,
    /// Window being resized: the edges being dragged, its frame and the
    /// mouse position when the drag started.
    resizing: Option<(WindowId, u8, Rect, (i32, i32))>,
    /// The last click on a title bar and when, to spot double clicks.
    title_click: Option<(WindowId, u64)>,
    /// Window that got the last mouse-down; it gets moves and the mouse-up.
    capture: Option<WindowId>,
    menu_open: bool,
    menu_hover: Option<usize>,
    /// Nobody's logged in: the KOS menu doesn't open.
    locked: bool,
    clock_second: u64,
    cascade: i32,
    /// `settings::generation()` when the desktop last applied them.
    settings_seen: u32,
    /// Modifier keys held now.
    alt: bool,
    meta: bool,
    shift: bool,
    /// Window ids, the most recently focused first (for Alt+Tab).
    recent: Vec<WindowId>,
    /// While Alt+Tab is held: which of `recent` is picked.
    switcher: Option<usize>,
    /// Notifications on screen, and when each came up.
    toasts: Vec<(Notification, u64)>,
    /// Every notification lately, newest first, and how many came since
    /// the list was last looked at.
    notes: VecDeque<Notification>,
    unread: usize,
    /// The list is open (the bell was clicked).
    panel_open: bool,
}

fn draw_background(s: &mut Surface) {
    let (top, bottom, logo) = crate::settings::wallpaper();
    s.fill_gradient(screen(), top, bottom);
    if crate::settings::is_on("desktop.logo") {
        let text = "KOS";
        let scale = 10;
        let x = screen_w() - text_width(text, scale) - 40;
        s.draw_text(x, screen_h() - TASKBAR_H - 8 * scale - 30, text, logo, scale, scale);
    }
}

/// The taskbar clock's text, as the clock settings say.
fn clock_text() -> String {
    use crate::settings::{get, is_on};
    let Some(t) = crate::drivers::rtc::local_now() else {
        // No clock chip: the uptime.
        let up = timer::uptime_ms() / 1000;
        return format!("{:02}:{:02}:{:02}", up / 3600, up / 60 % 60, up % 60);
    };
    let mut time = if get("clock.format") == "12h" {
        format!("{}:{:02}", (t.hour + 11) % 12 + 1, t.minute)
    } else {
        format!("{:02}:{:02}", t.hour, t.minute)
    };
    if is_on("clock.seconds") {
        time += &format!(":{:02}", t.second);
    }
    if get("clock.format") == "12h" {
        time += if t.hour < 12 { " am" } else { " pm" };
    }
    if is_on("clock.date") {
        format!("{} {} {}  {}", t.weekday_name(), t.month_name(), t.day, time)
    } else {
        time
    }
}

impl Wm {
    pub fn new() -> Self {
        crate::ui::font::apply_settings();
        let mut background = Surface::new(screen_w(), screen_h(), 0);
        draw_background(&mut background);
        Self {
            back: Surface::new(screen_w(), screen_h(), 0),
            background,
            windows: Vec::new(),
            taskbar: Vec::new(),
            focused: None,
            damage: screen(),
            cursor: (screen_w() / 2, screen_h() / 2),
            pointer: Pointer::Arrow,
            cursor_drawn: None,
            dragging: None,
            resizing: None,
            title_click: None,
            capture: None,
            menu_open: false,
            menu_hover: None,
            locked: false,
            clock_second: u64::MAX,
            cascade: 0,
            settings_seen: crate::settings::generation(),
            alt: false,
            meta: false,
            shift: false,
            recent: Vec::new(),
            switcher: None,
            toasts: Vec::new(),
            notes: VecDeque::new(),
            unread: 0,
            panel_open: false,
        }
    }

    /// Locks the desktop (nobody's logged in) or unlocks it.
    pub fn set_locked(&mut self, locked: bool) {
        self.locked = locked;
        if locked && self.menu_open {
            self.set_menu(false);
        }
    }

    /// Closes every window.
    pub fn close_all(&mut self) {
        let ids: Vec<WindowId> = self.windows.iter().map(|w| w.id).collect();
        for id in ids {
            self.close(id);
        }
    }

    pub fn has_windows(&self) -> bool {
        !self.windows.is_empty()
    }

    fn damage(&mut self, rect: Rect) {
        self.damage = self.damage.union(rect.intersect(screen()));
    }

    fn index_of(&self, id: WindowId) -> Option<usize> {
        self.windows.iter().position(|w| w.id == id)
    }

    // ---- window management ------------------------------------------------

    pub fn open(&mut self, id: WindowId, app: Box<dyn App>) {
        let (w, h) = app.size();
        let frame_w = w + 2 * BORDER;
        let frame_h = h + TITLE_H + 2 * BORDER;
        // Cascade new windows from the top left, wrapping before they'd
        // run off the screen.
        let step = 32 * self.cascade;
        let x = (40 + step).min((screen_w() - frame_w).max(0));
        let y = (30 + step).min((screen_h() - TASKBAR_H - frame_h).max(0));
        self.cascade = (self.cascade + 1) % 8;
        log::debug!("open window {} '{}' {}x{} at ({}, {})", id, app.title(), w, h, x, y);
        let resizable = app.resizable();
        let mut window = Window {
            id, title: app.title(), x, y, surface: Surface::new(w, h, apps::BG), app, shaded: false, resizable, restore: None,
            minimized: false,
        };
        window.redraw_content();
        self.damage(window.frame());
        self.windows.push(window);
        self.taskbar.push(id);
        self.focus(id);
    }

    pub fn close(&mut self, id: WindowId) {
        let Some(i) = self.index_of(id) else { return };
        let mut window = self.windows.remove(i);
        log::debug!("close window {} '{}'", id, window.title);
        window.app.on_close();
        self.taskbar.retain(|&t| t != id);
        self.recent.retain(|&t| t != id);
        if window.minimized {
            self.damage(taskbar());
        } else {
            self.damage(window.frame());
        }
        self.damage(taskbar());
        if self.switcher.is_some() {
            self.end_switcher(false);
        }
        if self.focused == Some(id) {
            self.focused = None;
            self.focus_top();
        }
        if self.capture == Some(id) { self.capture = None; }
        if matches!(self.dragging, Some((d, _, _)) if d == id) { self.dragging = None; }
        if matches!(self.resizing, Some((r, ..)) if r == id) { self.resizing = None; }
    }

    /// Gives the keyboard to the topmost window that isn't minimized.
    fn focus_top(&mut self) {
        if let Some(top) = self.windows.iter().rev().find(|w| !w.minimized).map(|w| w.id) {
            self.focus(top);
        }
    }

    /// Raises a window to the top (bringing it back if it was minimized)
    /// and gives it the keyboard.
    fn focus(&mut self, id: WindowId) {
        let Some(i) = self.index_of(id) else { return };
        let mut window = self.windows.remove(i);
        if window.minimized {
            window.minimized = false;
            log::trace!("restore window {} '{}'", id, window.title);
        }
        self.recent.retain(|&r| r != id);
        self.recent.insert(0, id);
        self.damage(window.frame());
        if let Some(old) = self.focused.and_then(|f| self.index_of(f)) {
            let frame = self.windows[old].frame();
            self.damage(frame);
        }
        if self.focused != Some(id) {
            log::trace!("focus window {} '{}'", id, window.title);
        }
        self.windows.push(window);
        self.focused = Some(id);
        self.damage(taskbar());
    }

    /// Hides window `i`, leaving its taskbar button; the keyboard goes to
    /// the next window down.
    fn minimize(&mut self, i: usize) {
        let window = &mut self.windows[i];
        if window.minimized {
            return;
        }
        window.minimized = true;
        let (id, frame) = (window.id, window.frame());
        log::trace!("minimize window {} '{}'", id, window.title);
        self.damage(frame);
        self.damage(taskbar());
        if self.capture == Some(id) { self.capture = None; }
        if matches!(self.dragging, Some((d, _, _)) if d == id) { self.dragging = None; }
        if matches!(self.resizing, Some((r, ..)) if r == id) { self.resizing = None; }
        if self.focused == Some(id) {
            self.focused = None;
            self.focus_top();
        }
    }

    fn toggle_shade(&mut self, i: usize) {
        let old = self.windows[i].frame();
        let window = &mut self.windows[i];
        window.shaded = !window.shaded;
        log::trace!("{} window {} '{}'", if window.shaded { "shade" } else { "unshade" }, window.id, window.title);
        let new = window.frame();
        self.damage(old.union(new));
    }

    /// Moves and resizes window `i` to `frame`, telling the app if its
    /// content area changed size.
    fn set_frame(&mut self, i: usize, frame: Rect) {
        let old = self.windows[i].frame();
        let window = &mut self.windows[i];
        window.x = frame.x;
        window.y = frame.y;
        let (w, h) = (frame.w - 2 * BORDER, frame.h - TITLE_H - 2 * BORDER);
        if (w, h) != (window.surface.width, window.surface.height) {
            window.app.resize(w, h);
            window.surface = Surface::new(w, h, apps::BG);
            window.redraw_content();
        }
        let new = self.windows[i].frame();
        self.damage(old.union(new));
    }

    fn toggle_maximize(&mut self, i: usize) {
        if !self.windows[i].resizable { return; }
        if self.windows[i].shaded {
            self.toggle_shade(i);
        }
        let to = match self.windows[i].restore.take() {
            Some(restore) => restore,
            None => {
                self.windows[i].restore = Some(self.windows[i].frame());
                work_area()
            }
        };
        let window = &self.windows[i];
        log::trace!("{} window {} '{}'", if window.restore.is_some() { "maximize" } else { "restore" }, window.id, window.title);
        self.set_frame(i, to);
    }

    /// The frame window `i` would have with `edges` dragged by (dx, dy)
    /// from `start`, kept at least its minimum size and on the screen.
    fn resized_frame(&self, i: usize, edges: u8, start: Rect, dx: i32, dy: i32) -> Rect {
        let (min_w, min_h) = self.windows[i].min_frame();
        let (mut left, mut top, mut right, mut bottom) = (start.x, start.y, start.right(), start.bottom());
        if edges & LEFT != 0 { left = (left + dx).clamp(0, right - min_w); }
        if edges & RIGHT != 0 { right = (right + dx).clamp(left + min_w, screen_w().max(left + min_w)); }
        if edges & TOP != 0 { top = (top + dy).clamp(0, bottom - min_h); }
        if edges & BOTTOM != 0 { bottom = (bottom + dy).clamp(top + min_h, work_area().bottom().max(top + min_h)); }
        Rect::new(left, top, right - left, bottom - top)
    }

    fn window_at(&self, x: i32, y: i32) -> Option<usize> {
        self.windows.iter().rposition(|w| !w.minimized && w.frame().contains(x, y))
    }

    /// The window the mouse is on, and the edges it would grab there. Just
    /// outside a resizable window's border still counts as on it, unless
    /// another window is on top there.
    fn hit(&self, x: i32, y: i32) -> Option<(usize, u8)> {
        let i = self.windows.iter().rposition(|w| !w.minimized && (w.frame().contains(x, y) || w.edges_at(x, y) != 0))?;
        Some((i, self.windows[i].edges_at(x, y)))
    }

    pub fn handle_request(&mut self, req: Request) {
        match req {
            Request::Open { id, app } => self.open(id, app),
            Request::Close(id) => self.close(id),
        }
    }

    // ---- input -------------------------------------------------------------

    pub fn handle_input(&mut self, event: InputEvent) {
        match event {
            InputEvent::MouseMove { x, y } => self.mouse_move(x as i32, y as i32),
            InputEvent::MouseButton { button, pressed } => {
                let (x, y) = self.cursor;
                if pressed { self.mouse_down(x, y, button) } else { self.mouse_up(x, y, button) }
            }
            InputEvent::Scroll(clicks) => {
                if let Some(i) = self.focused.and_then(|f| self.index_of(f)) {
                    self.send_mouse(i, MouseEvent::Scroll(clicks));
                }
            }
            InputEvent::Key { key, pressed: true, ctrl } => self.key_down(key, ctrl),
            InputEvent::Key { key, pressed: false, .. } => match key {
                Key::Alt => {
                    self.alt = false;
                    if !self.meta { self.end_switcher(true); }
                }
                Key::Meta => {
                    self.meta = false;
                    if !self.alt { self.end_switcher(true); }
                }
                Key::Shift => self.shift = false,
                _ => {}
            },
        }
    }

    fn key_down(&mut self, key: Key, ctrl: bool) {
        match key {
            Key::Alt => self.alt = true,
            Key::Meta => self.meta = true,
            Key::Shift => self.shift = true,
            _ => {}
        }
        // Alt+Tab / Cmd+Tab: through the windows, most recent first.
        if key == Key::Tab && (self.alt || self.meta) {
            self.step_switcher(!self.shift);
            return;
        }
        if self.switcher.is_some() {
            match key {
                Key::Escape => self.end_switcher(false),
                Key::Left | Key::Up => self.step_switcher(false),
                Key::Right | Key::Down => self.step_switcher(true),
                Key::Enter => self.end_switcher(true),
                _ => {}
            }
            return;
        }
        if key == Key::Escape && self.menu_open {
            self.set_menu(false);
            return;
        }
        let Some(i) = self.focused.and_then(|f| self.index_of(f)) else { return };
        match key {
            Key::Other(KEY_F4) if self.alt => {
                let id = self.windows[i].id;
                self.close(id);
                return;
            }
            Key::Char('m' | 'M') if self.meta => {
                self.minimize(i);
                return;
            }
            Key::Char(c) if self.clipboard_key(i, c, ctrl) => return,
            // Other Cmd shortcuts aren't typing.
            Key::Char(_) if self.meta => return,
            _ => {}
        }
        if self.windows[i].app.on_key(key, ctrl) {
            self.redraw_window(i);
        }
    }

    /// Copy (C) or paste (V) for window `i`, if `c` with the modifiers
    /// held asks for it: Cmd or Ctrl+Shift always, plain Ctrl where the app
    /// wants it. Returns whether the key was used up.
    fn clipboard_key(&mut self, i: usize, c: char, ctrl: bool) -> bool {
        let wanted = self.meta || (ctrl && (c.is_ascii_uppercase() || self.windows[i].app.ctrl_clipboard()));
        if !wanted {
            return false;
        }
        match c.to_ascii_lowercase() {
            'c' => match self.windows[i].app.copy() {
                Some(text) => {
                    crate::ui::window::set_clipboard(&text);
                    true
                }
                // Nothing to copy: Cmd and Ctrl+Shift still use the key up.
                None => self.meta || c.is_ascii_uppercase(),
            },
            'v' => {
                let text = crate::ui::window::clipboard();
                if !text.is_empty() && self.windows[i].app.paste(&text) {
                    self.redraw_window(i);
                    true
                } else {
                    self.meta || c.is_ascii_uppercase()
                }
            }
            _ => false,
        }
    }

    // ---- Alt+Tab -----------------------------------------------------------

    /// Where the switcher goes: the middle of the screen, a row a window.
    fn switcher_rect(&self) -> Rect {
        let h = 44 + self.recent.len() as i32 * SWITCHER_ROW_H + 10;
        Rect::new((screen_w() - SWITCHER_W) / 2, (work_area().h - h) / 2, SWITCHER_W, h)
    }

    /// Opens the switcher on the window after the focused one, or moves its
    /// pick on (or back).
    fn step_switcher(&mut self, forward: bool) {
        let n = self.recent.len();
        if n == 0 {
            return;
        }
        if self.menu_open {
            self.set_menu(false);
        }
        let next = match self.switcher {
            // Window 0 is the one in front, unless it's minimized or nothing
            // has the keyboard: then it's the one to go to.
            None if self.focused != Some(self.recent[0]) => 0,
            None => if forward { 1 % n } else { n - 1 },
            Some(at) if forward => (at + 1) % n,
            Some(at) => (at + n - 1) % n,
        };
        self.switcher = Some(next);
        self.damage(self.switcher_rect());
    }

    /// Closes the switcher, going to the window picked if `go`.
    fn end_switcher(&mut self, go: bool) {
        let Some(at) = self.switcher.take() else { return };
        self.damage(self.switcher_rect());
        if go {
            if let Some(&id) = self.recent.get(at) {
                self.focus(id);
                if let Some(i) = self.index_of(id) {
                    if self.windows[i].shaded {
                        self.toggle_shade(i);
                    }
                }
            }
        }
    }

    fn draw_switcher(&mut self, picked: usize) {
        let r = self.switcher_rect();
        let titles: Vec<(String, bool)> = self.recent.iter()
            .filter_map(|&id| self.windows.iter().find(|w| w.id == id))
            .map(|w| (w.title.clone(), w.minimized))
            .collect();
        let s = &mut self.back;
        s.fill_rect(r, rgb(0x24, 0x28, 0x32));
        s.rect_outline(r, rgb(0x5a, 0x60, 0x70));
        s.draw_text(r.x + 14, r.y + 12, "Switch to", rgb(0xa0, 0xa8, 0xb8), 1, 2);
        for (i, (title, minimized)) in titles.iter().enumerate() {
            let row = Rect::new(r.x + 8, r.y + 40 + i as i32 * SWITCHER_ROW_H, r.w - 16, SWITCHER_ROW_H - 2);
            if i == picked {
                s.fill_rect(row, apps::ACCENT);
            }
            let note = if *minimized { "  (minimized)" } else { "" };
            let room = row.w - 20 - text_width(note, 1);
            let title = crate::ui::gfx::fit_text(title, room, 1, 2);
            let w = s.draw_text(row.x + 10, row.y + 7, &title, 0x00ffffff, 1, 2);
            if *minimized {
                s.draw_text(row.x + 10 + w, row.y + 7, note, rgb(0xb0, 0xb8, 0xc8), 1, 2);
            }
        }
    }

    fn redraw_window(&mut self, i: usize) {
        self.windows[i].redraw_content();
        let content = self.windows[i].content();
        self.damage(content);
    }

    fn send_mouse(&mut self, i: usize, event: MouseEvent) {
        if self.windows[i].app.on_mouse(event) {
            self.redraw_window(i);
        }
    }

    fn mouse_move(&mut self, x: i32, y: i32) {
        self.cursor = (x, y);
        if let Some((id, edges, start, (sx, sy))) = self.resizing {
            if let Some(i) = self.index_of(id) {
                let frame = self.resized_frame(i, edges, start, x - sx, y - sy);
                self.set_frame(i, frame);
            }
            return;
        }
        self.pointer = match self.hit(x, y) {
            Some((_, edges)) if edges != 0 && self.capture.is_none() && self.dragging.is_none() => Pointer::Resize(edges),
            _ => Pointer::Arrow,
        };
        if let Some((id, gx, gy)) = self.dragging {
            if let Some(i) = self.index_of(id) {
                let old = self.windows[i].frame();
                // Keep the title bar reachable.
                self.windows[i].x = (x - gx).clamp(-old.w + 60, screen_w() - 60);
                self.windows[i].y = (y - gy).clamp(0, screen_h() - TASKBAR_H - TITLE_H);
                let new = self.windows[i].frame();
                self.damage(old.union(new));
            }
            return;
        }
        if self.menu_open {
            let hover = self.menu_item_at(x, y);
            if hover != self.menu_hover {
                self.menu_hover = hover;
                self.damage(self.menu_rect());
            }
        }
        // Moves go to the window holding the mouse, otherwise the one under it.
        let target = match self.capture {
            Some(id) => self.index_of(id).map(|i| (i, true)),
            None => self.window_at(x, y).map(|i| (i, false)),
        };
        if let Some((i, dragging)) = target {
            let c = self.windows[i].content();
            self.send_mouse(i, MouseEvent::Move { x: x - c.x, y: y - c.y, dragging });
        }
    }

    fn mouse_down(&mut self, x: i32, y: i32, button: MouseButton) {
        if self.panel_open {
            if self.panel_clear().contains(x, y) {
                self.notes.clear();
                self.damage(self.panel_rect());
                return;
            }
            if self.panel_rect().contains(x, y) {
                return;
            }
            self.set_panel(false);
            if self.bell().contains(x, y) {
                return;
            }
        }
        // A click on a notification puts it away.
        if let Some(i) = self.toast_rects().iter().position(|r| r.contains(x, y)) {
            self.dismiss_toast(i);
            return;
        }
        if self.bell().contains(x, y) {
            self.set_panel(true);
            return;
        }
        if self.menu_open {
            let item = self.menu_item_at(x, y);
            self.set_menu(false);
            match item.map(|i| MENU[i]) {
                Some((_, Some(app))) => self.open(crate::ui::window::next_id(), app()),
                Some((name, None)) => {
                    match name {
                        "Log out" => crate::users::log_out(),
                        "Reboot" => { crate::process::shutdown_programs(); crate::arch::psci::reboot() },
                        "Power off" => { crate::process::shutdown_programs(); crate::arch::psci::power_off() },
                        _ => {}
                    }
                }
                None => {}
            }
            if item.is_some() || start_button().contains(x, y) {
                return;
            }
        }
        if taskbar().contains(x, y) {
            if start_button().contains(x, y) {
                if !self.locked {
                    self.set_menu(true);
                }
            } else if let Some(i) = self.task_button_at(x, y) {
                // The window in front minimizes; any other comes to the front.
                let id = self.taskbar[i];
                let Some(w) = self.index_of(id) else { return };
                if self.focused == Some(id) && !self.windows[w].minimized {
                    self.minimize(w);
                } else {
                    self.focus(id);
                    let top = self.windows.len() - 1;
                    if self.windows[top].shaded {
                        self.toggle_shade(top);
                    }
                }
            }
            return;
        }
        let Some((i, edges)) = self.hit(x, y) else {
            // Clicked the desktop.
            if let Some(f) = self.focused.take().and_then(|f| self.index_of(f)) {
                let frame = self.windows[f].frame();
                self.damage(frame);
                self.damage(taskbar());
            }
            return;
        };
        let id = self.windows[i].id;
        self.focus(id);
        let i = self.windows.len() - 1;
        let window = &self.windows[i];
        if window.close_box().contains(x, y) {
            self.close(id);
        } else if window.resizable && window.maximize_box().contains(x, y) {
            self.toggle_maximize(i);
        } else if window.minimize_box().contains(x, y) {
            self.minimize(i);
        } else if window.shade_box().contains(x, y) {
            self.toggle_shade(i);
        } else if edges != 0 && button == MouseButton::Left {
            self.resizing = Some((id, edges, window.frame(), (x, y)));
            self.pointer = Pointer::Resize(edges);
        } else if window.title_bar().contains(x, y) {
            let now = timer::uptime_ms();
            let double = matches!(self.title_click, Some((last, at)) if last == id && now - at <= crate::settings::double_click_ms());
            self.title_click = if double { None } else { Some((id, now)) };
            if double {
                self.toggle_maximize(i);
                return;
            }
            if let Some(restore) = window.restore {
                // Dragging a maximized window out: back to its old size,
                // with the cursor the same way along its title bar.
                let frame = window.frame();
                let gx = ((x - frame.x) as i64 * restore.w as i64 / frame.w.max(1) as i64) as i32;
                self.windows[i].restore = None;
                self.set_frame(i, Rect::new(x - gx, frame.y, restore.w, restore.h));
                self.dragging = Some((id, gx, y - frame.y));
            } else {
                self.dragging = Some((id, x - window.x, y - window.y));
            }
        } else if window.content().contains(x, y) {
            let c = window.content();
            self.capture = Some(id);
            self.send_mouse(i, MouseEvent::Down { x: x - c.x, y: y - c.y, button });
        }
    }

    fn mouse_up(&mut self, x: i32, y: i32, button: MouseButton) {
        self.dragging = None;
        if self.resizing.take().is_some() {
            self.pointer = match self.hit(x, y) {
                Some((_, edges)) if edges != 0 => Pointer::Resize(edges),
                _ => Pointer::Arrow,
            };
        }
        if let Some(i) = self.capture.take().and_then(|id| self.index_of(id)) {
            let c = self.windows[i].content();
            self.send_mouse(i, MouseEvent::Up { x: x - c.x, y: y - c.y, button });
        }
    }

    // ---- taskbar & menu ----------------------------------------------------

    fn task_button(&self, i: usize) -> Rect {
        Rect::new(start_button().right() + 8 + i as i32 * (TASK_BUTTON_W + 4), start_button().y, TASK_BUTTON_W, start_button().h)
    }

    fn task_button_at(&self, x: i32, y: i32) -> Option<usize> {
        (0..self.taskbar.len()).find(|&i| self.task_button(i).contains(x, y))
    }

    fn menu_rect(&self) -> Rect {
        let h = MENU.len() as i32 * MENU_ITEM_H + 8;
        Rect::new(start_button().x, taskbar().y - h, MENU_W, h)
    }

    fn menu_item_at(&self, x: i32, y: i32) -> Option<usize> {
        let menu = self.menu_rect();
        if !menu.contains(x, y) { return None; }
        let i = ((y - menu.y - 4) / MENU_ITEM_H) as usize;
        (i < MENU.len()).then_some(i)
    }

    fn set_menu(&mut self, open: bool) {
        self.menu_open = open;
        self.menu_hover = None;
        self.damage(self.menu_rect());
        self.damage(start_button());
    }

    fn draw_taskbar(&mut self) {
        let bell_x = self.bell().x;
        let s = &mut self.back;
        s.fill_gradient(taskbar(), rgb(0x2a, 0x2e, 0x38), rgb(0x16, 0x18, 0x1e));
        s.fill_rect(Rect::new(0, taskbar().y, screen_w(), 1), rgb(0x50, 0x56, 0x64));
        let (top, bottom) = if self.menu_open { TITLE_FOCUSED } else { (rgb(0x3c, 0x6c, 0xb0), rgb(0x24, 0x48, 0x80)) };
        s.fill_gradient(start_button(), top, bottom);
        s.draw_text(start_button().x + (start_button().w - text_width("KOS", 1)) / 2, start_button().y + 4, "KOS", 0x00ffffff, 1, 2);
        for (i, &id) in self.taskbar.iter().enumerate() {
            let Some(w) = self.windows.iter().find(|w| w.id == id) else { continue };
            let r = Rect::new(start_button().right() + 8 + i as i32 * (TASK_BUTTON_W + 4), start_button().y, TASK_BUTTON_W, start_button().h);
            // Leave room for the bell and the clock at the right.
            if r.right() > bell_x - 8 { break; }
            let focused = self.focused == Some(w.id);
            s.fill_rect(r, if focused { rgb(0x4a, 0x50, 0x60) } else { rgb(0x32, 0x36, 0x40) });
            s.rect_outline(r, rgb(0x5a, 0x60, 0x70));
            let title = crate::ui::gfx::fit_text(&w.title, TASK_BUTTON_W - 16, 1, 2);
            let color = if w.minimized { rgb(0x98, 0x9e, 0xac) } else { 0x00ffffff };
            s.draw_text(r.x + 8, r.y + 4, &title, color, 1, 2);
        }
        let clock = clock_text();
        s.draw_text(screen_w() - text_width(&clock, 1) - 12, start_button().y + 4, &clock, rgb(0xd0, 0xd4, 0xdc), 1, 2);
        self.draw_bell();
    }

    // ---- notifications -----------------------------------------------------

    /// Takes new notifications and puts away toasts whose time is up.
    fn notifications(&mut self) {
        let before = self.toasts_area();
        let mode = crate::settings::get("notifications");
        let mut changed = false;
        for n in notify::take() {
            changed = true;
            self.notes.push_front(n.clone());
            self.notes.truncate(NOTES_MAX);
            if self.panel_open {
                self.damage(self.panel_rect());
            } else {
                self.unread += 1;
            }
            if mode != "off" {
                if mode == "on" {
                    crate::sound::ui_beep();
                }
                self.toasts.insert(0, (n, timer::uptime_ms()));
                self.toasts.truncate(TOASTS_MAX);
            }
        }
        let now = timer::uptime_ms();
        let count = self.toasts.len();
        self.toasts.retain(|(n, at)| n.urgent || now - at < TOAST_MS);
        if changed || self.toasts.len() != count {
            self.damage(before.union(self.toasts_area()));
            self.damage(self.bell());
        }
    }

    /// The lines of `text` that fit `width` pixels, word by word (at most
    /// `max`, the last cut short with "...").
    fn wrap(text: &str, width: i32, max: usize) -> Vec<String> {
        let mut lines: Vec<String> = Vec::new();
        let mut line = String::new();
        for word in text.split_whitespace() {
            let candidate = if line.is_empty() { String::from(word) } else { format!("{} {}", line, word) };
            if text_width_sized(&candidate, 1, 2) <= width || line.is_empty() {
                line = candidate;
            } else {
                lines.push(core::mem::replace(&mut line, String::from(word)));
            }
        }
        if !line.is_empty() {
            lines.push(line);
        }
        if lines.len() > max {
            lines.truncate(max);
            let last = lines[max - 1].clone() + " ...";
            lines[max - 1] = fit_text(&last, width, 1, 2);
        }
        lines.iter().map(|l| fit_text(l, width, 1, 2)).collect()
    }

    fn toast_height(n: &Notification) -> i32 {
        let lines = Self::wrap(&n.body, TOAST_W - 28, TOAST_LINES).len() as i32;
        30 + lines * 18 + 10
    }

    /// Where each toast is, newest at the top right.
    fn toast_rects(&self) -> Vec<Rect> {
        let mut y = 10;
        self.toasts.iter().map(|(n, _)| {
            let h = Self::toast_height(n);
            let r = Rect::new(screen_w() - TOAST_W - 10, y, TOAST_W, h);
            y += h + 8;
            r
        }).collect()
    }

    fn toasts_area(&self) -> Rect {
        self.toast_rects().iter().fold(Rect::EMPTY, |a, r| a.union(*r))
    }

    fn dismiss_toast(&mut self, i: usize) {
        let before = self.toasts_area();
        self.toasts.remove(i);
        self.damage(before);
    }

    fn draw_toasts(&mut self) {
        let rects = self.toast_rects();
        let s = &mut self.back;
        for ((n, _), r) in self.toasts.iter().zip(rects) {
            s.fill_rect(r, rgb(0x26, 0x2a, 0x34));
            s.rect_outline(r, rgb(0x50, 0x56, 0x64));
            s.fill_rect(Rect::new(r.x, r.y, 4, r.h), if n.urgent { rgb(0xd0, 0x6a, 0x40) } else { apps::ACCENT });
            let meta = if n.time.is_empty() { n.from.clone() } else { format!("{}  {}", n.from, n.time) };
            let meta_w = text_width_sized(&meta, 1, 1);
            s.draw_text(r.right() - 10 - meta_w, r.y + 10, &meta, rgb(0x90, 0x98, 0xa8), 1, 1);
            let title = fit_text(&n.title, r.w - 34 - meta_w, 1, 2);
            s.draw_text(r.x + 14, r.y + 7, &title, 0x00ffffff, 1, 2);
            for (i, line) in Self::wrap(&n.body, TOAST_W - 28, TOAST_LINES).iter().enumerate() {
                s.draw_text(r.x + 14, r.y + 30 + i as i32 * 18, line, rgb(0xc8, 0xcc, 0xd4), 1, 2);
            }
        }
    }

    /// The bell in the taskbar, left of the clock: opens the list.
    fn bell(&self) -> Rect {
        let clock_x = screen_w() - text_width(&clock_text(), 1) - 12;
        Rect::new(clock_x - 40, start_button().y, 30, start_button().h)
    }

    fn draw_bell(&mut self) {
        let r = self.bell();
        let s = &mut self.back;
        if self.panel_open {
            s.fill_rect(r, rgb(0x4a, 0x50, 0x60));
        }
        let color = rgb(0xd0, 0xd4, 0xdc);
        let (cx, top) = (r.x + r.w / 2, r.y + 5);
        // A bell: a knob, a dome widening down, a rim and a clapper.
        s.fill_rect(Rect::new(cx - 1, top, 2, 2), color);
        for row in 0..9 {
            let half = 3 + row / 3;
            s.fill_rect(Rect::new(cx - half, top + 2 + row, 2 * half, 1), color);
        }
        s.fill_rect(Rect::new(cx - 7, top + 11, 14, 2), color);
        s.fill_rect(Rect::new(cx - 2, top + 14, 4, 2), color);
        if self.unread > 0 {
            let label = if self.unread > 9 { String::from("9+") } else { format!("{}", self.unread) };
            let w = text_width_sized(&label, 1, 1).max(8) + 6;
            let badge = Rect::new(r.right() - w + 2, r.y, w, 13);
            s.fill_rect(badge, rgb(0xd0, 0x4a, 0x4a));
            s.draw_text(badge.x + (badge.w - text_width_sized(&label, 1, 1)) / 2, badge.y + 2, &label, 0x00ffffff, 1, 1);
        }
    }

    fn panel_rect(&self) -> Rect {
        let rows = self.notes.len().clamp(1, 10) as i32;
        let h = 40 + rows * PANEL_ROW_H + 6;
        let x = (self.bell().right() - PANEL_W).max(0);
        Rect::new(x, taskbar().y - h - 4, PANEL_W, h)
    }

    fn panel_clear(&self) -> Rect {
        let p = self.panel_rect();
        Rect::new(p.right() - 70, p.y + 8, 60, 24)
    }

    fn set_panel(&mut self, open: bool) {
        // Its size changes with what's in it: put back what it covered.
        self.damage(self.panel_rect());
        self.panel_open = open;
        if open {
            self.unread = 0;
            if self.menu_open {
                self.set_menu(false);
            }
        }
        self.damage(self.panel_rect());
        self.damage(self.bell());
    }

    fn draw_panel(&mut self) {
        let p = self.panel_rect();
        let clear = self.panel_clear();
        let s = &mut self.back;
        s.fill_rect(p, rgb(0xf4, 0xf5, 0xf7));
        s.rect_outline(p, rgb(0x30, 0x34, 0x40));
        s.draw_text(p.x + 12, p.y + 12, "Notifications", apps::FG, 1, 2);
        if self.notes.is_empty() {
            s.draw_text(p.x + 12, p.y + 52, "Nothing new", rgb(0x80, 0x80, 0x80), 1, 2);
            return;
        }
        apps::draw_button(s, clear, "Clear", false);
        for (i, n) in self.notes.iter().take(10).enumerate() {
            let row = Rect::new(p.x + 6, p.y + 40 + i as i32 * PANEL_ROW_H, p.w - 12, PANEL_ROW_H - 4);
            s.fill_rect(row, 0x00ffffff);
            s.fill_rect(Rect::new(row.x, row.y, 3, row.h), if n.urgent { rgb(0xd0, 0x6a, 0x40) } else { apps::ACCENT });
            let meta = if n.time.is_empty() { n.from.clone() } else { format!("{}  {}", n.from, n.time) };
            let meta_w = text_width_sized(&meta, 1, 1);
            s.draw_text(row.right() - 8 - meta_w, row.y + 8, &meta, rgb(0x80, 0x80, 0x80), 1, 1);
            s.draw_text(row.x + 10, row.y + 5, &fit_text(&n.title, row.w - 28 - meta_w, 1, 2), apps::FG, 1, 2);
            let body = fit_text(&n.body.replace('\n', " "), row.w - 20, 1, 2);
            s.draw_text(row.x + 10, row.y + 27, &body, rgb(0x50, 0x50, 0x50), 1, 2);
        }
    }

    fn draw_menu(&mut self) {
        let menu = self.menu_rect();
        let s = &mut self.back;
        s.fill_rect(menu, rgb(0xf4, 0xf5, 0xf7));
        s.rect_outline(menu, rgb(0x30, 0x34, 0x40));
        for (i, (label, _)) in MENU.iter().enumerate() {
            let r = Rect::new(menu.x + 4, menu.y + 4 + i as i32 * MENU_ITEM_H, menu.w - 8, MENU_ITEM_H);
            let hover = self.menu_hover == Some(i);
            if hover { s.fill_rect(r, apps::ACCENT); }
            s.draw_text(r.x + 10, r.y + 7, label, if hover { 0x00ffffff } else { apps::FG }, 1, 2);
        }
    }

    // ---- rendering ---------------------------------------------------------

    /// Applies changed settings the desktop owns: the resolution, the
    /// wallpaper, and the clock (redrawn with the taskbar).
    fn apply_settings(&mut self) {
        let (w, h) = crate::settings::resolution();
        if (w, h) != (display::width(), display::height()) {
            match display::set_mode(w, h) {
                Ok(()) => self.screen_resized(),
                Err(e) => log::warn!("can't switch to {}x{}: {}", w, h, e),
            }
        }
        // A new font: every window's text is drawn again with it.
        if crate::ui::font::apply_settings() {
            for i in 0..self.windows.len() {
                self.windows[i].redraw_content();
            }
        }
        draw_background(&mut self.background);
        self.damage(screen());
    }

    /// Fits everything to the display's new size.
    fn screen_resized(&mut self) {
        let (w, h) = (screen_w(), screen_h());
        // Let the old buffers go before making the new ones.
        self.back = Surface::new(0, 0, 0);
        self.background = Surface::new(0, 0, 0);
        self.back = Surface::new(w, h, 0);
        self.background = Surface::new(w, h, 0);
        self.cursor = (self.cursor.0.clamp(0, w - 1), self.cursor.1.clamp(0, h - 1));
        // The new framebuffer has no cursor on it.
        self.cursor_drawn = None;
        self.dragging = None;
        self.resizing = None;
        self.menu_open = false;
        for i in 0..self.windows.len() {
            if self.windows[i].restore.is_some() {
                self.set_frame(i, work_area());
                continue;
            }
            // Shrink what no longer fits (if it can), then keep its title
            // bar on screen.
            let mut frame = self.windows[i].frame();
            let resize = self.windows[i].resizable && !self.windows[i].shaded;
            if resize {
                let (min_w, min_h) = self.windows[i].min_frame();
                frame.w = frame.w.min(w).max(min_w);
                frame.h = frame.h.min(work_area().h).max(min_h);
            }
            frame.x = frame.x.clamp(0, (w - frame.w).max(0));
            frame.y = frame.y.clamp(0, (work_area().bottom() - frame.h).max(0));
            if resize {
                self.set_frame(i, frame);
            } else {
                (self.windows[i].x, self.windows[i].y) = (frame.x, frame.y);
            }
        }
        self.damage = screen();
    }

    /// Lets apps update (clock, terminal output, ...) and damages what changed.
    pub fn tick(&mut self) {
        let generation = crate::settings::generation();
        if generation != self.settings_seen {
            self.settings_seen = generation;
            self.apply_settings();
        }
        for i in 0..self.windows.len() {
            if self.windows[i].app.tick() {
                self.redraw_window(i);
            }
        }
        self.notifications();
        let second = timer::uptime_ms() / 1000;
        if second != self.clock_second {
            self.clock_second = second;
            self.damage(taskbar());
        }
    }

    fn draw_window(back: &mut Surface, w: &Window, focused: bool) {
        let frame = w.frame();
        back.rect_outline(frame, if focused { rgb(0x20, 0x40, 0x70) } else { rgb(0x40, 0x44, 0x4c) });
        let bar = w.title_bar();
        let (top, bottom) = if focused { TITLE_FOCUSED } else { TITLE_UNFOCUSED };
        back.fill_gradient(bar, top, bottom);
        let title = crate::ui::gfx::fit_text(&w.title, bar.w - w.buttons() * (CLOSE_SIZE + 4) - 20, 1, 2);
        back.draw_text(bar.x + 8, bar.y + 4, &title, 0x00ffffff, 1, 2);
        let close = w.close_box();
        back.fill_rect(close, if focused { rgb(0xd0, 0x4a, 0x4a) } else { rgb(0x8a, 0x8e, 0x98) });
        back.line(close.x + 4, close.y + 4, close.right() - 5, close.bottom() - 5, 2, 0x00ffffff);
        back.line(close.right() - 5, close.y + 4, close.x + 4, close.bottom() - 5, 2, 0x00ffffff);
        // Maximize button: a box, or two overlapping ones while maximized.
        if w.resizable {
            let max = w.maximize_box();
            back.fill_rect(max, if focused { rgb(0x5c, 0x8e, 0xc8) } else { rgb(0x8a, 0x8e, 0x98) });
            back.rect_outline(max, if focused { rgb(0x20, 0x40, 0x70) } else { rgb(0x5c, 0x61, 0x6b) });
            if w.restore.is_some() {
                back.rect_outline(Rect::new(max.x + 6, max.y + 3, 7, 6), 0x00ffffff);
                back.fill_rect(Rect::new(max.x + 3, max.y + 6, 7, 7), if focused { rgb(0x5c, 0x8e, 0xc8) } else { rgb(0x8a, 0x8e, 0x98) });
                back.rect_outline(Rect::new(max.x + 3, max.y + 6, 7, 7), 0x00ffffff);
                back.fill_rect(Rect::new(max.x + 3, max.y + 6, 7, 2), 0x00ffffff);
            } else {
                back.rect_outline(Rect::new(max.x + 3, max.y + 3, CLOSE_SIZE - 6, CLOSE_SIZE - 6), 0x00ffffff);
                back.fill_rect(Rect::new(max.x + 3, max.y + 3, CLOSE_SIZE - 6, 2), 0x00ffffff);
            }
        }
        // Minimize button: a line along its bottom.
        let min = w.minimize_box();
        back.fill_rect(min, if focused { rgb(0x5c, 0x8e, 0xc8) } else { rgb(0x8a, 0x8e, 0x98) });
        back.rect_outline(min, if focused { rgb(0x20, 0x40, 0x70) } else { rgb(0x5c, 0x61, 0x6b) });
        back.fill_rect(Rect::new(min.x + 4, min.bottom() - 6, CLOSE_SIZE - 8, 2), 0x00ffffff);
        // Shade button: a bar while open, a downward chevron while shaded.
        let shade = w.shade_box();
        back.fill_rect(shade, if focused { rgb(0x5c, 0x8e, 0xc8) } else { rgb(0x8a, 0x8e, 0x98) });
        back.rect_outline(shade, if focused { rgb(0x20, 0x40, 0x70) } else { rgb(0x5c, 0x61, 0x6b) });
        if w.shaded {
            let mid = shade.x + CLOSE_SIZE / 2;
            back.line(shade.x + 4, shade.y + 6, mid, shade.bottom() - 6, 2, 0x00ffffff);
            back.line(shade.right() - 5, shade.y + 6, mid, shade.bottom() - 6, 2, 0x00ffffff);
        } else {
            back.fill_rect(Rect::new(shade.x + 4, shade.y + 4, CLOSE_SIZE - 8, 3), 0x00ffffff);
        }
        if !w.shaded {
            let c = w.content();
            back.blit(&w.surface, c.x, c.y);
        }
    }

    /// Redraws the damaged region, puts it on screen, and moves the cursor.
    pub fn render(&mut self) {
        let fb = display::pixels();
        let damage = self.damage;
        // Everything copied to `fb` this frame, for the display to show.
        let mut shown = Rect::EMPTY;
        self.damage = Rect::EMPTY;
        if !damage.is_empty() {
            let started = timer::now();
            crate::stats::inc(&crate::stats::FRAMES_RENDERED);
            self.back.set_clip(damage);
            self.back.blit(&self.background, 0, 0);
            for w in &self.windows {
                if !w.minimized && !w.frame().intersect(damage).is_empty() {
                    Self::draw_window(&mut self.back, w, self.focused == Some(w.id));
                }
            }
            if !taskbar().intersect(damage).is_empty() {
                self.draw_taskbar();
            }
            if self.menu_open {
                self.draw_menu();
            }
            self.draw_toasts();
            if self.panel_open {
                self.draw_panel();
            }
            if let Some(picked) = self.switcher {
                self.draw_switcher(picked);
            }
            self.back.reset_clip();
            self.copy_to_screen(fb, damage);
            shown = damage;
            log::trace!("rendered {}x{} at ({}, {}) in {} us", damage.w, damage.h, damage.x, damage.y,
                (timer::now() - started) * 1_000_000 / timer::frequency());
            // The cursor may stick out of the damage (a resize cursor is
            // centered on the window's edge): put back all of what was
            // under it, not just the damaged part.
            if let Some((at, pointer)) = self.cursor_drawn {
                if !pointer.rect(at).intersect(damage).is_empty() {
                    self.copy_to_screen(fb, pointer.rect(at));
                    shown = shown.union(pointer.rect(at));
                    self.cursor_drawn = None;
                }
            }
        }
        if self.cursor_drawn != Some((self.cursor, self.pointer)) {
            if let Some((at, pointer)) = self.cursor_drawn.take() {
                self.copy_to_screen(fb, pointer.rect(at));
                shown = shown.union(pointer.rect(at));
            }
            self.draw_cursor(fb);
            shown = shown.union(self.pointer.rect(self.cursor));
        }
        let r = shown.intersect(screen());
        if !r.is_empty() {
            display::flush(r.x as usize, r.y as usize, r.w as usize, r.h as usize);
        }
    }

    fn copy_to_screen(&self, fb: &mut [u32], rect: Rect) {
        let r = rect.intersect(screen());
        if r.is_empty() { return; }
        let width = self.back.width;
        for y in r.y..r.bottom() {
            let start = (y * width + r.x) as usize;
            fb[start..start + r.w as usize].copy_from_slice(&self.back.pixels[start..start + r.w as usize]);
        }
    }

    fn draw_cursor(&mut self, fb: &mut [u32]) {
        let r = self.pointer.rect(self.cursor);
        for row in 0..r.h {
            for col in 0..r.w {
                let b = self.pointer.pixel(col as usize, row as usize);
                let (x, y) = (r.x + col, r.y + row);
                if b == b' ' || !screen().contains(x, y) { continue; }
                fb[(y * self.back.width + x) as usize] = if b == b'X' { 0 } else { 0x00ffffff };
            }
        }
        self.cursor_drawn = Some((self.cursor, self.pointer));
    }
}
