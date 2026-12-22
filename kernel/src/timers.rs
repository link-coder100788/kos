//! Program timers: alarm, setitimer (ITIMER_REAL) and timer_create.
//!
//! Each program has up to MAX_TIMERS timers, numbered by its libc: 0 is
//! the ITIMER_REAL timer (alarm and setitimer), the rest are POSIX timers.
//! A timer sends a signal when it's due, and again every `interval` if it
//! has one. One kernel task sleeps until the next timer is due.
//!
//! Timers are kept here, not in the process table, so the timer task's wait
//! condition can look at them (it runs with IRQs masked; see `wait`).

use alloc::collections::BTreeMap;
use crate::arch::timer;
use crate::scheduler::{self, wait::WaitQueue, TaskId};
use crate::std::lock::irq_mutex::IrqMutex;

/// How many timers a program may have (ids 0..MAX_TIMERS).
pub const MAX_TIMERS: u32 = 32;
/// SIGALRM.
pub const SIGALRM: u32 = 14;

#[derive(Clone, Copy)]
struct Timer {
    /// When it's next due (timer counter).
    due: u64,
    /// Counter ticks between signals after the first; 0: only once.
    interval: u64,
    /// 0: sends nothing (SIGEV_NONE: it only counts down).
    signal: u32,
}

/// (program, timer id) -> timer. Only armed timers are here.
static TIMERS: IrqMutex<BTreeMap<(TaskId, u32), Timer>> = IrqMutex::new(BTreeMap::new());
/// Woken when a timer is set, so the timer task looks again.
static CHANGED: WaitQueue = WaitQueue::new();

fn ns_to_ticks(ns: u64) -> u64 {
    // Rounded up: a timer never goes off early.
    ((ns as u128 * timer::frequency() as u128).div_ceil(1_000_000_000)) as u64
}

fn ticks_to_ns(ticks: u64) -> u64 {
    (ticks as u128 * 1_000_000_000 / timer::frequency() as u128) as u64
}

/// Sets (value_ns 0: disarms) timer `id` of program `pid`, to send `signal`
/// (0: nothing) in `value_ns` and then every `interval_ns`. Returns what it was set to
/// before: (ns until due, interval ns), (0, 0) if it wasn't armed.
pub fn set(pid: TaskId, id: u32, signal: u32, value_ns: u64, interval_ns: u64) -> Result<(u64, u64), &'static str> {
    if id >= MAX_TIMERS {
        return Err("bad timer");
    }
    if signal >= crate::process::NSIG {
        return Err("bad signal");
    }
    let old = {
        let mut timers = TIMERS.lock();
        let old = if value_ns == 0 {
            timers.remove(&(pid, id))
        } else {
            let due = timer::now().saturating_add(ns_to_ticks(value_ns));
            timers.insert((pid, id), Timer { due, interval: ns_to_ticks(interval_ns), signal })
        };
        old.map_or((0, 0), |t| remaining(&t))
    };
    CHANGED.wake_all();
    Ok(old)
}

/// What timer `id` of program `pid` is set to: (ns until due, interval
/// ns), (0, 0) if it isn't armed.
pub fn get(pid: TaskId, id: u32) -> (u64, u64) {
    TIMERS.lock().get(&(pid, id)).map_or((0, 0), remaining)
}

fn remaining(t: &Timer) -> (u64, u64) {
    // A due timer that hasn't fired yet still has a moment left, so
    // alarm() never returns 0 for an armed timer.
    let left = ticks_to_ns(t.due.saturating_sub(timer::now())).max(1);
    (left, ticks_to_ns(t.interval))
}

/// Forgets program `pid`'s timers: all of them when it ends, all but the
/// ITIMER_REAL one when it execs (`keep_real`).
pub fn forget(pid: TaskId, keep_real: bool) {
    TIMERS.lock().retain(|&(p, id), _| p != pid || (keep_real && id == 0));
}

/// The timer task: sends each timer's signal when it's due.
pub extern "C" fn timer_task() -> ! {
    loop {
        let next = TIMERS.lock().values().map(|t| t.due).min();
        let now = timer::now();
        if next.is_none_or(|due| due > now) {
            // Wakes when the soonest timer is due, or one is set (which
            // might be sooner).
            let seen = next;
            CHANGED.wait_until_deadline(next, || TIMERS.lock().values().map(|t| t.due).min() != seen);
            continue;
        }
        // Takes the due timers out of the lock (signalling takes the
        // process table's lock), rearming the repeating ones.
        let mut due = alloc::vec::Vec::new();
        {
            let mut timers = TIMERS.lock();
            timers.retain(|&(pid, _), t| {
                if t.due > now {
                    return true;
                }
                if t.signal != 0 {
                    due.push((pid, t.signal));
                }
                if t.interval == 0 {
                    return false;
                }
                // Missed periods (a busy machine) are skipped, not sent in
                // a burst: only one of each signal is pending anyway.
                let missed = (now - t.due) / t.interval + 1;
                t.due += missed * t.interval;
                true
            });
        }
        for (pid, sig) in due {
            if crate::process::signal(pid, sig).is_err() {
                // The program has gone.
                forget(pid, false);
            }
        }
    }
}

/// Starts the timer task.
pub fn init() {
    scheduler::spawn("timers", timer_task);
}
