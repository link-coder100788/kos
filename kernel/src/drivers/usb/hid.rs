//! USB HID boot-protocol keyboards and mice, turned into `input` events.
//!
//! A boot keyboard report is 8 bytes: modifier bits, a reserved byte, and
//! up to 6 keys held (HID usage IDs). A boot mouse report is buttons, X
//! and Y movement, and (on most mice, even in boot protocol) the wheel.
//! Keyboards only report changes, so held keys repeat here.

use core::sync::atomic::{AtomicUsize, Ordering};
use crate::arch::timer;
use crate::drivers::display;
use crate::drivers::input::{self, InputEvent, Key, MouseButton};

/// HID boot interface protocols.
pub const KEYBOARD: u8 = 1;
pub const MOUSE: u8 = 2;

/// How many keyboards and mice are plugged in.
pub static ATTACHED: AtomicUsize = AtomicUsize::new(0);

/// How long a key is held before it repeats, and how often then.
const REPEAT_DELAY_MS: u64 = 500;
const REPEAT_EVERY_MS: u64 = 33;

/// HID keyboard usages 0..0x68 as Linux key codes (Linux's hid_keyboard
/// table), which `input::translate_key` understands.
const USAGE_TO_LINUX: [u8; 0x68] = [
    0, 0, 0, 0, 30, 48, 46, 32, 18, 33, 34, 35, 23, 36, 37, 38,
    50, 49, 24, 25, 16, 19, 31, 20, 22, 47, 17, 45, 21, 44, 2, 3,
    4, 5, 6, 7, 8, 9, 10, 11, 28, 1, 14, 15, 57, 12, 13, 26,
    27, 43, 43, 39, 40, 41, 51, 52, 53, 58, 59, 60, 61, 62, 63, 64,
    65, 66, 67, 68, 87, 88, 99, 70, 119, 110, 102, 104, 111, 107, 109, 106,
    105, 108, 103, 69, 98, 55, 74, 78, 96, 79, 80, 81, 75, 76, 77, 71,
    72, 73, 82, 83, 86, 127, 116, 117,
];

/// Modifier bits 0..8 (left Ctrl, Shift, Alt, GUI, then the right ones) as
/// Linux key codes.
const MODIFIERS: [u16; 8] = [29, 42, 56, 125, 97, 54, 100, 126];
const KEY_CAPSLOCK: u16 = 58;

pub struct Hid {
    protocol: u8,
    /// The last report (keyboard: modifiers + 6 keys; mouse: buttons).
    last: [u8; 8],
    shift: bool,
    ctrl: bool,
    caps: bool,
    /// The key that repeats while held, and when it next does.
    repeat: Option<(u16, u64)>,
}

impl Hid {
    pub fn new(protocol: u8) -> Self {
        log::info!("usb: {} attached", if protocol == KEYBOARD { "keyboard" } else { "mouse" });
        ATTACHED.fetch_add(1, Ordering::Relaxed);
        Self { protocol, last: [0; 8], shift: false, ctrl: false, caps: false, repeat: None }
    }

    pub fn report(&mut self, r: &[u8]) {
        match self.protocol {
            KEYBOARD if r.len() >= 8 => self.keyboard(r),
            MOUSE if r.len() >= 3 => self.mouse(r),
            _ => {}
        }
    }

    fn key(&mut self, code: u16, pressed: bool) {
        if code == KEY_CAPSLOCK && pressed {
            self.caps = !self.caps;
        }
        let key = input::translate_key(code, self.shift, self.caps);
        match key {
            Key::Shift => self.shift = pressed,
            Key::Ctrl => self.ctrl = pressed,
            _ => {}
        }
        input::push(InputEvent::Key { key, pressed, ctrl: self.ctrl });
    }

    fn keyboard(&mut self, r: &[u8]) {
        // Every key held reads 1 when too many are (phantom state): ignore.
        if r[2..8].iter().all(|&k| k == 1) {
            return;
        }
        let (old_mods, new_mods) = (self.last[0], r[0]);
        for bit in 0..8 {
            let (was, is) = (old_mods & 1 << bit != 0, new_mods & 1 << bit != 0);
            if was != is {
                self.key(MODIFIERS[bit], is);
            }
        }
        let old: [u8; 6] = self.last[2..8].try_into().unwrap();
        let new: [u8; 6] = r[2..8].try_into().unwrap();
        for &u in old.iter().filter(|&&u| u >= 4 && !new.contains(&u)) {
            if let Some(code) = linux_code(u) {
                self.key(code, false);
                if self.repeat.is_some_and(|(c, _)| c == code) {
                    self.repeat = None;
                }
            }
        }
        for &u in new.iter().filter(|&&u| u >= 4 && !old.contains(&u)) {
            if let Some(code) = linux_code(u) {
                self.key(code, true);
                // The newest key repeats, but not modifiers or Caps Lock.
                self.repeat = (code != KEY_CAPSLOCK).then(|| (code, timer::uptime_ms() + REPEAT_DELAY_MS));
            }
        }
        self.last[..8].copy_from_slice(&r[..8]);
    }

    fn mouse(&mut self, r: &[u8]) {
        let (old, new) = (self.last[0], r[0]);
        let (dx, dy) = (r[1] as i8 as isize, r[2] as i8 as isize);
        if dx != 0 || dy != 0 {
            let (x, y) = input::pointer();
            let x = (x as isize + dx).clamp(0, (display::width() as isize - 1).max(0)) as usize;
            let y = (y as isize + dy).clamp(0, (display::height() as isize - 1).max(0)) as usize;
            input::push(InputEvent::MouseMove { x, y });
        }
        for (bit, button) in [(0, MouseButton::Left), (1, MouseButton::Right), (2, MouseButton::Middle)] {
            let (was, is) = (old & 1 << bit != 0, new & 1 << bit != 0);
            if was != is {
                input::push(InputEvent::MouseButton { button, pressed: is });
            }
        }
        if r.len() >= 4 && r[3] != 0 {
            input::push(InputEvent::Scroll(r[3] as i8 as i32));
        }
        self.last[0] = new;
    }

    /// Repeats the held key when it's time. Called every few ms.
    pub fn tick(&mut self) {
        if let Some((code, at)) = self.repeat {
            let now = timer::uptime_ms();
            if now >= at {
                self.key(code, true);
                self.repeat = Some((code, now + REPEAT_EVERY_MS));
            }
        }
    }

    /// The device went: lets go of everything it held.
    pub fn unplugged(&self) {
        ATTACHED.fetch_sub(1, Ordering::Relaxed);
        if self.protocol == KEYBOARD {
            for bit in 0..8 {
                if self.last[0] & 1 << bit != 0 {
                    input::push(InputEvent::Key { key: input::translate_key(MODIFIERS[bit], false, false), pressed: false, ctrl: false });
                }
            }
        } else {
            for (bit, button) in [(0, MouseButton::Left), (1, MouseButton::Right), (2, MouseButton::Middle)] {
                if self.last[0] & 1 << bit != 0 {
                    input::push(InputEvent::MouseButton { button, pressed: false });
                }
            }
        }
    }
}

fn linux_code(usage: u8) -> Option<u16> {
    USAGE_TO_LINUX.get(usage as usize).copied().filter(|&c| c != 0).map(|c| c as u16)
}
