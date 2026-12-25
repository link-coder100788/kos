//! Pseudo-terminals: a pair of descriptors that act like a terminal, for
//! a program (sshd) that wants to give another one (a shell) a terminal
//! of its own.
//!
//! What's written to the master is what's "typed": it goes through the
//! line discipline (the pty's own termios) and comes out of the slave.
//! With `ICANON` that means whole lines, edited with erase (DEL),
//! word-erase (^W) and kill (^U), ended by Enter or ^D, and echoed back
//! to the master; without it, the bytes as they come (`VMIN`/`VTIME`
//! say how long a read waits). With `ISIG`, ^C and ^\ aren't input: they
//! send SIGINT and SIGQUIT to the terminal's foreground process group.
//!
//! What's written to the slave comes out of the master, with '\n' made
//! "\r\n" (`OPOST` + `ONLCR`).
//!
//! A session leader makes a slave its controlling terminal (TIOCSCTTY):
//! its group starts as the foreground one, and tcsetpgrp changes that.
//! Once the master is closed, the slave's reads are at the end of input,
//! its writes fail, and every program in the session gets SIGHUP. Once
//! every slave is closed, the master's reads are at the end of input.

use alloc::collections::VecDeque;
use alloc::string::String;
use alloc::sync::Arc;
use alloc::vec::Vec;
use core::sync::atomic::{AtomicU32, AtomicU64, AtomicUsize, Ordering};
use crate::fd::{Fd, Object, POLLHUP, POLLIN, POLLOUT, POLL_WAKE};
use crate::process::{self, SIGHUP, SIGINT, SIGQUIT, SIGWINCH};
use crate::scheduler::{self, wait::WaitQueue, TaskId};
use crate::std::lock::irq_mutex::IrqMutex;
use crate::tty::*;

/// The longest line ICANON gathers (more is dropped, as on Linux).
const MAX_CANON: usize = 4096;
/// How much typed-but-unread input and unread output a pty holds.
const INPUT_MAX: usize = 64 * 1024;
const OUTPUT_MAX: usize = 64 * 1024;

pub struct Pty {
    /// Its number: the N in /dev/pts/N (ttyname).
    pub number: u32,
    state: IrqMutex<State>,
    /// Woken (with `POLL_WAKE`) whenever input, output or an end changes.
    changed: WaitQueue,
    /// Counts every change to the input, so a waiting read sees one.
    input_gen: AtomicU64,
    masters: AtomicUsize,
    slaves: AtomicUsize,
    /// The session it's the controlling terminal of (0: none), and that
    /// session's foreground process group.
    session: AtomicU64,
    foreground: AtomicU64,
}

struct State {
    termios: Termios,
    /// struct winsize: rows, columns, x pixels, y pixels.
    winsize: [u16; 4],
    /// ICANON: the line being typed, and finished lines waiting to be
    /// read (an empty one, from ^D on an empty line, is the end of input).
    edit: Vec<u8>,
    lines: VecDeque<Vec<u8>>,
    /// Without ICANON: bytes waiting to be read.
    raw: VecDeque<u8>,
    /// What the slave wrote (and echoes), for the master.
    output: VecDeque<u8>,
    /// The last byte typed was VLNEXT (^V): take the next one as it is.
    literal_next: bool,
}

/// Termios for a new pty: like the console's, plus ^W and ^V.
fn initial_termios() -> Termios {
    let mut t = DEFAULT;
    t.lflag |= ECHOCTL | ECHOKE;
    t.cc[VWERASE] = 0x17;
    t.cc[VLNEXT] = 0x16;
    t
}

static NEXT_NUMBER: AtomicU32 = AtomicU32::new(0);

/// A new pseudo-terminal: (master, slave).
pub fn open() -> (Fd, Fd) {
    let pty = Arc::new(Pty {
        number: NEXT_NUMBER.fetch_add(1, Ordering::Relaxed),
        state: IrqMutex::new(State {
            termios: initial_termios(),
            winsize: [24, 80, 0, 0],
            edit: Vec::new(),
            lines: VecDeque::new(),
            raw: VecDeque::new(),
            output: VecDeque::new(),
            literal_next: false,
        }),
        changed: WaitQueue::new(),
        input_gen: AtomicU64::new(0),
        masters: AtomicUsize::new(1),
        slaves: AtomicUsize::new(1),
        session: AtomicU64::new(0),
        foreground: AtomicU64::new(0),
    });
    (Arc::new(Object::PtyMaster(pty.clone())), Arc::new(Object::PtySlave(pty)))
}

/// Whether `c` is the (enabled) special character at `cc[index]`.
fn is_char(t: &Termios, index: usize, c: u8) -> bool {
    c != 0 && t.cc[index] == c
}

impl State {
    /// Adds bytes to the output, as written by the slave.
    fn put_output(&mut self, data: &[u8]) {
        let onlcr = self.termios.oflag & OPOST != 0 && self.termios.oflag & ONLCR != 0;
        for &b in data {
            if b == b'\n' && onlcr {
                self.output.push_back(b'\r');
            }
            self.output.push_back(b);
        }
    }

    /// Echoes a typed byte, if echo is on: control characters as ^X with
    /// ECHOCTL.
    fn echo(&mut self, c: u8) {
        if self.termios.lflag & ECHO == 0 {
            return;
        }
        if self.termios.lflag & ECHOCTL != 0 && (c < 0x20 && c != b'\n' && c != b'\t' || c == 0x7f) {
            self.output.extend([b'^', c ^ 0x40]);
        } else {
            self.put_output(&[c]);
        }
    }

    /// Erases the last character of the line being typed (all of its
    /// bytes, for UTF-8), rubbing it out on the screen with ECHOE.
    fn erase_char(&mut self) {
        let Some(mut last) = self.edit.pop() else { return };
        if self.termios.iflag & IUTF8 != 0 {
            while last & 0xc0 == 0x80 {
                match self.edit.pop() {
                    Some(b) => last = b,
                    None => break,
                }
            }
        }
        let t = self.termios;
        if t.lflag & ECHO != 0 && t.lflag & ECHOE != 0 {
            // A control character was echoed as two columns.
            let wide = t.lflag & ECHOCTL != 0 && (last < 0x20 && last != b'\t' || last == 0x7f);
            for _ in 0..if wide { 2 } else { 1 } {
                self.output.extend(*b"\x08 \x08");
            }
        }
    }

    /// Takes one typed byte through the line discipline. Returns the
    /// signal it sends, if it's ^C or ^\.
    fn input(&mut self, mut c: u8) -> Option<u32> {
        let t = self.termios;
        if t.iflag & ISTRIP != 0 {
            c &= 0x7f;
        }
        let literal = core::mem::take(&mut self.literal_next);
        let canonical = t.lflag & ICANON != 0;
        if !literal {
            c = t.translate(c)?;
            if t.lflag & ISIG != 0 && (is_char(&t, VINTR, c) || is_char(&t, VQUIT, c)) {
                if t.lflag & NOFLSH == 0 {
                    self.edit.clear();
                    self.lines.clear();
                    self.raw.clear();
                }
                self.echo(c);
                return Some(if is_char(&t, VINTR, c) { SIGINT } else { SIGQUIT });
            }
            if canonical {
                if t.lflag & IEXTEN != 0 && is_char(&t, VLNEXT, c) {
                    self.literal_next = true;
                    return None;
                }
                if is_char(&t, VERASE, c) {
                    self.erase_char();
                    return None;
                }
                if t.lflag & IEXTEN != 0 && is_char(&t, VWERASE, c) {
                    while self.edit.last().is_some_and(|b| b.is_ascii_whitespace()) {
                        self.erase_char();
                    }
                    while self.edit.last().is_some_and(|b| !b.is_ascii_whitespace()) {
                        self.erase_char();
                    }
                    return None;
                }
                if is_char(&t, VKILL, c) {
                    if t.lflag & (ECHOKE | ECHOE) != 0 {
                        while !self.edit.is_empty() {
                            self.erase_char();
                        }
                    } else {
                        self.edit.clear();
                        self.echo(c);
                        if t.lflag & ECHOK != 0 {
                            self.put_output(b"\n");
                        }
                    }
                    return None;
                }
                if is_char(&t, VEOF, c) {
                    // What's typed so far is read without a newline; on an
                    // empty line, it's the end of input.
                    let line = core::mem::take(&mut self.edit);
                    self.lines.push_back(line);
                    return None;
                }
                if c == b'\n' || is_char(&t, VEOL, c) {
                    self.edit.push(c);
                    let line = core::mem::take(&mut self.edit);
                    self.lines.push_back(line);
                    if t.lflag & ECHO != 0 || (c == b'\n' && t.lflag & ECHONL != 0) {
                        self.put_output(&[c]);
                    }
                    return None;
                }
            }
        }
        if canonical {
            if self.edit.len() < MAX_CANON - 1 {
                self.edit.push(c);
                self.echo(c);
            }
        } else if self.raw.len() < INPUT_MAX {
            self.raw.push_back(c);
            self.echo(c);
        }
        None
    }

    /// Whether a slave read would get something now.
    fn readable(&self) -> bool {
        if self.termios.lflag & ICANON != 0 { !self.lines.is_empty() } else { !self.raw.is_empty() }
    }

    /// Changes the settings, moving input between lines and raw bytes if
    /// ICANON changes.
    fn set_termios(&mut self, t: &Termios) {
        let was = self.termios.lflag & ICANON != 0;
        let now = t.lflag & ICANON != 0;
        self.termios = *t;
        if was && !now {
            for line in core::mem::take(&mut self.lines) {
                self.raw.extend(line);
            }
            let edit = core::mem::take(&mut self.edit);
            self.raw.extend(edit);
        } else if !was && now {
            for b in core::mem::take(&mut self.raw) {
                self.edit.push(b);
                if b == b'\n' {
                    let line = core::mem::take(&mut self.edit);
                    self.lines.push_back(line);
                }
            }
        }
    }
}

impl Pty {
    fn wake(&self) {
        self.changed.wake_all();
        POLL_WAKE.wake_all();
    }

    fn input_changed(&self) {
        self.input_gen.fetch_add(1, Ordering::AcqRel);
        self.wake();
    }

    fn hung_up(&self) -> bool {
        self.masters.load(Ordering::Acquire) == 0
    }

    /// Sends `sig` to the foreground process group, if there is one.
    fn signal_foreground(&self, sig: u32) {
        let pgid = self.foreground.load(Ordering::Acquire);
        if pgid != 0 {
            let _ = process::signal_group(pgid, sig, false);
        }
    }

    /// The master's write: `data` is typed.
    pub fn master_write(&self, data: &[u8]) -> usize {
        let mut signals: Vec<u32> = Vec::new();
        {
            let mut st = self.state.lock();
            for &b in data {
                if let Some(sig) = st.input(b) {
                    signals.push(sig);
                }
            }
        }
        self.input_changed();
        for sig in signals {
            self.signal_foreground(sig);
        }
        data.len()
    }

    /// The master's read: what the slave wrote, and echoes.
    pub fn master_read(&self, buf: &mut [u8], wait: bool) -> Result<Option<usize>, String> {
        loop {
            {
                let mut st = self.state.lock();
                if !st.output.is_empty() {
                    let n = st.output.len().min(buf.len());
                    for (i, b) in st.output.drain(..n).enumerate() {
                        buf[i] = b;
                    }
                    drop(st);
                    self.wake();
                    return Ok(Some(n));
                }
            }
            if self.slaves.load(Ordering::Acquire) == 0 || scheduler::current_killed() {
                return Ok(Some(0));
            }
            if !wait {
                return Ok(None);
            }
            if process::signal_pending() {
                return Err(String::from("interrupted"));
            }
            self.changed.wait_until(|| {
                !self.state.lock().output.is_empty() || self.slaves.load(Ordering::Acquire) == 0
                    || process::signal_pending() || scheduler::current_killed()
            });
        }
    }

    /// The slave's read: a line (ICANON), or the bytes typed so far.
    pub fn slave_read(&self, buf: &mut [u8], wait: bool) -> Result<Option<usize>, String> {
        let mut deadline = None;
        loop {
            let seen = self.input_gen.load(Ordering::Acquire);
            {
                let mut st = self.state.lock();
                let t = st.termios;
                if t.lflag & ICANON != 0 {
                    if let Some(line) = st.lines.front_mut() {
                        let n = line.len().min(buf.len());
                        buf[..n].copy_from_slice(&line[..n]);
                        line.drain(..n);
                        // An empty line is the end of input (^D), read once.
                        if line.is_empty() {
                            st.lines.pop_front();
                        }
                        return Ok(Some(n));
                    }
                } else {
                    let (min, time_ms) = (t.min(), t.time_ms());
                    let want = min.min(buf.len()).max(1);
                    let have = st.raw.len();
                    // Enough, or a timer ran out, or VMIN 0 VTIME 0 (poll).
                    let timed_out = deadline.is_some_and(|d| crate::arch::timer::now() >= d);
                    if have >= want || (have > 0 && timed_out) || (min == 0 && (time_ms == 0 || timed_out)) {
                        let n = have.min(buf.len());
                        for (i, b) in st.raw.drain(..n).enumerate() {
                            buf[i] = b;
                        }
                        return Ok(Some(n));
                    }
                    // VTIME times the whole read with VMIN 0, else the gap
                    // after the first byte.
                    if time_ms > 0 && deadline.is_none() && (min == 0 || have > 0) {
                        deadline = Some(crate::arch::timer::deadline_after_ms(time_ms));
                    }
                    if self.hung_up() || !wait {
                        let n = have.min(buf.len());
                        if n == 0 && !self.hung_up() {
                            return Ok(None);
                        }
                        for (i, b) in st.raw.drain(..n).enumerate() {
                            buf[i] = b;
                        }
                        return Ok(Some(n));
                    }
                }
            }
            if self.hung_up() || scheduler::current_killed() {
                return Ok(Some(0));
            }
            if !wait {
                return Ok(None);
            }
            if process::signal_pending() {
                return Err(String::from("interrupted"));
            }
            self.changed.wait_until_deadline(deadline, || {
                self.input_gen.load(Ordering::Acquire) != seen || self.hung_up()
                    || process::signal_pending() || scheduler::current_killed()
            });
        }
    }

    /// The slave's write: shows `data` on the terminal (the master reads it).
    pub fn slave_write(&self, data: &[u8], wait: bool) -> Result<Option<usize>, String> {
        let mut done = 0;
        loop {
            if self.hung_up() {
                return if done > 0 { Ok(Some(done)) } else { Err(String::from("the terminal hung up")) };
            }
            {
                let mut st = self.state.lock();
                let room = OUTPUT_MAX.saturating_sub(st.output.len()).min(data.len() - done);
                if room > 0 {
                    st.put_output(&data[done..done + room]);
                    done += room;
                }
            }
            self.wake();
            if done == data.len() || scheduler::current_killed() {
                return Ok(Some(done));
            }
            if !wait {
                return Ok(if done == 0 { None } else { Some(done) });
            }
            self.changed.wait_until(|| {
                self.state.lock().output.len() < OUTPUT_MAX || self.hung_up() || scheduler::current_killed()
            });
        }
    }

    pub fn master_ready(&self) -> u16 {
        let mut r = POLLOUT;
        if !self.state.lock().output.is_empty() {
            r |= POLLIN;
        }
        if self.slaves.load(Ordering::Acquire) == 0 {
            r |= POLLIN | POLLHUP;
        }
        r
    }

    pub fn slave_ready(&self) -> u16 {
        let st = self.state.lock();
        let mut r = 0;
        if st.readable() {
            r |= POLLIN;
        }
        if st.output.len() < OUTPUT_MAX {
            r |= POLLOUT;
        }
        drop(st);
        if self.hung_up() {
            r |= POLLIN | POLLHUP;
        }
        r
    }

    pub fn termios(&self) -> Termios {
        self.state.lock().termios
    }

    /// tcsetattr; `flush` (TCSAFLUSH) drops unread input first.
    pub fn set_termios(&self, t: &Termios, flush: bool) {
        {
            let mut st = self.state.lock();
            if flush {
                st.edit.clear();
                st.lines.clear();
                st.raw.clear();
            }
            st.set_termios(t);
        }
        self.input_changed();
    }

    /// tcflush: drops input typed but not yet read.
    pub fn flush_input(&self) {
        {
            let mut st = self.state.lock();
            st.edit.clear();
            st.lines.clear();
            st.raw.clear();
        }
        self.input_changed();
    }

    pub fn winsize(&self) -> [u16; 4] {
        self.state.lock().winsize
    }

    /// TIOCSWINSZ: a new size, which the foreground group hears about
    /// (SIGWINCH) if it changed.
    pub fn set_winsize(&self, size: [u16; 4]) {
        let changed = {
            let mut st = self.state.lock();
            core::mem::replace(&mut st.winsize, size) != size
        };
        if changed {
            self.signal_foreground(SIGWINCH);
        }
    }

    /// TIOCSCTTY: makes this the calling session leader's controlling
    /// terminal, unless another live session has it.
    pub fn make_controlling(&self) -> Result<(), &'static str> {
        let (me, pgid, sid) = process::my_ids().ok_or("not a program")?;
        if sid != me {
            return Err("not permitted: only a session's leader can take a controlling terminal");
        }
        let owner = self.session.load(Ordering::Acquire);
        if owner != 0 && owner != sid && process::session_alive(owner) {
            return Err("not permitted: that terminal belongs to another session");
        }
        self.session.store(sid, Ordering::Release);
        self.foreground.store(pgid, Ordering::Release);
        Ok(())
    }

    /// tcgetpgrp: the foreground group (0 if there's none).
    pub fn foreground(&self) -> TaskId {
        self.foreground.load(Ordering::Acquire)
    }

    /// tcsetpgrp: only from the session this is the controlling terminal
    /// of, and to a group in it.
    pub fn set_foreground(&self, pgid: TaskId) -> Result<(), &'static str> {
        let (_, _, sid) = process::my_ids().ok_or("not a program")?;
        if self.session.load(Ordering::Acquire) != sid {
            return Err("not a terminal: it isn't the caller's controlling terminal");
        }
        if !process::group_in_session(pgid, sid) {
            return Err("not permitted: no such process group in the session");
        }
        self.foreground.store(pgid, Ordering::Release);
        Ok(())
    }

    /// The master's descriptor is gone: hang up.
    pub fn master_closed(&self) {
        if self.masters.fetch_sub(1, Ordering::AcqRel) == 1 {
            self.wake();
            let sid = self.session.swap(0, Ordering::AcqRel);
            if sid != 0 {
                process::signal_session(sid, SIGHUP);
            }
        }
    }

    /// A slave descriptor is gone.
    pub fn slave_closed(&self) {
        self.slaves.fetch_sub(1, Ordering::AcqRel);
        self.wake();
    }
}

#[cfg(feature = "test")]
pub mod tests {
    use super::*;

    fn pair() -> (Fd, Fd) {
        open()
    }

    fn read_now(f: &Fd) -> Vec<u8> {
        let mut buf = [0u8; 256];
        match f.read(&mut buf, false) {
            Ok(Some(n)) => buf[..n].to_vec(),
            _ => Vec::new(),
        }
    }

    fn test_pty_gives_lines_with_echo() {
        let (m, s) = pair();
        m.write(b"ls -l", true).unwrap();
        assert_eq!(read_now(&s), b"", "no line until Enter");
        m.write(b"\r", true).unwrap();
        assert_eq!(read_now(&s), b"ls -l\n");
        assert_eq!(read_now(&m), b"ls -l\r\n", "echoed, with Enter as \\r\\n");
    }

    fn test_pty_line_editing() {
        let (m, s) = pair();
        m.write(b"helo\x7flo wor\x17world\r", true).unwrap();
        assert_eq!(read_now(&s), b"hello world\n");
        m.write(b"junk\x15ok\r", true).unwrap();
        assert_eq!(read_now(&s), b"ok\n");
    }

    fn test_pty_end_of_input() {
        let (m, s) = pair();
        m.write(b"part\x04", true).unwrap();
        assert_eq!(read_now(&s), b"part", "^D sends what's typed without a newline");
        m.write(b"\x04", true).unwrap();
        let mut buf = [0u8; 8];
        assert_eq!(s.read(&mut buf, false), Ok(Some(0)), "^D on an empty line is the end of input");
    }

    fn test_pty_output_gets_crlf() {
        let (m, s) = pair();
        s.write(b"a\nb\n", true).unwrap();
        assert_eq!(read_now(&m), b"a\r\nb\r\n");
    }

    fn test_pty_raw_mode() {
        let (m, s) = pair();
        let Object::PtySlave(pty) = &*s else { panic!() };
        let mut t = pty.termios();
        t.lflag &= !(ICANON | ECHO);
        pty.set_termios(&t, false);
        m.write(b"x\x7f", true).unwrap();
        assert_eq!(read_now(&s), b"x\x7f", "raw: bytes as typed, DEL included");
        assert_eq!(read_now(&m), b"", "no echo");
    }

    fn test_pty_hangup() {
        let (m, s) = pair();
        drop(m);
        let mut buf = [0u8; 8];
        assert_eq!(s.read(&mut buf, true), Ok(Some(0)), "end of input once the master is closed");
        assert!(s.write(b"x", true).is_err());
        let (m, s) = pair();
        drop(s);
        assert_eq!(m.read(&mut buf, true), Ok(Some(0)), "end of input once every slave is closed");
    }

    pub fn run() {
        crate::test::run_all(&[
            &test_pty_gives_lines_with_echo,
            &test_pty_line_editing,
            &test_pty_end_of_input,
            &test_pty_output_gets_crlf,
            &test_pty_raw_mode,
            &test_pty_hangup,
        ]);
    }
}
