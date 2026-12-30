//! Notifications: short messages from programs (window syscall 10, the
//! libc's `notify`) or the kernel (a program crashed) that pop up in the
//! desktop's top-right corner and wait in the list behind the taskbar's
//! bell.
//!
//! Anyone may post one, from any task. They queue here until the UI task
//! (`Wm::tick`) takes them; the `notifications` setting says whether they
//! pop up with a sound (on), without one (quiet), or only go in the list
//! (off).

use alloc::collections::VecDeque;
use alloc::string::String;
use alloc::vec::Vec;
use core::sync::atomic::{AtomicU64, Ordering};
use crate::std::lock::irq_mutex::IrqMutex;

/// Longest title and body kept, in characters.
pub const TITLE_MAX: usize = 80;
pub const BODY_MAX: usize = 400;
/// Notifications waiting for the desktop, at most.
const PENDING_MAX: usize = 32;

#[derive(Clone)]
pub struct Notification {
    pub id: u64,
    /// Who sent it: a program's name, or "KOS".
    pub from: String,
    pub title: String,
    pub body: String,
    /// Stays on screen until clicked, instead of going after a few seconds.
    pub urgent: bool,
    /// The local time it came, as the taskbar clock shows it ("14:05").
    pub time: String,
}

static PENDING: IrqMutex<VecDeque<Notification>> = IrqMutex::new(VecDeque::new());
static NEXT_ID: AtomicU64 = AtomicU64::new(1);

fn cut(text: &str, max: usize) -> String {
    let text = text.trim();
    match text.char_indices().nth(max) {
        Some((at, _)) => String::from(&text[..at]) + "...",
        None => String::from(text),
    }
}

/// The time now, as hh:mm.
fn now() -> String {
    match crate::drivers::rtc::local_now() {
        Some(t) => alloc::format!("{:02}:{:02}", t.hour, t.minute),
        None => String::new(),
    }
}

/// Posts a notification and returns its id (0 if too many are waiting
/// already). Safe from any task.
pub fn post(from: &str, title: &str, body: &str, urgent: bool) -> u64 {
    let id = NEXT_ID.fetch_add(1, Ordering::Relaxed);
    let n = Notification { id, from: cut(from, 24), title: cut(title, TITLE_MAX), body: cut(body, BODY_MAX), urgent, time: now() };
    log::info!("notification from {}: {}{}{}", n.from, n.title, if n.body.is_empty() { "" } else { ": " }, n.body);
    {
        let mut pending = PENDING.lock();
        if pending.len() >= PENDING_MAX {
            return 0;
        }
        pending.push_back(n);
    }
    crate::ui::task::wake_ui();
    id
}

/// Takes the notifications posted since last time (the UI task).
pub fn take() -> Vec<Notification> {
    PENDING.lock().drain(..).collect()
}

pub fn has_pending() -> bool {
    !PENDING.lock().is_empty()
}
