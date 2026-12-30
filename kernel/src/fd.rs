//! File descriptors: what a program's numbered handles (0 stdin, 1 stdout,
//! 2 stderr, then whatever it opens) point at.
//!
//! - `Console`: writes print on the console; reads take a line typed there,
//!   but only for a program started with `run` (anyone else reads the end
//!   of input straight away). Ctrl+D on an empty line is the end of input.
//!   The console's termios settings (`tty`) can turn off echo, or make
//!   reads take bytes as they're typed (raw mode).
//! - `Null`: writes are thrown away, reads are the end of input. A program
//!   started with `bg` has it for 0-2.
//! - `File`: an open file. The filesystem reads and writes whole files, so
//!   opening one reads all of it into memory; reads, writes and seeks work
//!   on that copy, and it's written back once the last descriptor for it
//!   is closed (or its program ends).
//! - a pipe's two ends: bytes written to one come out of the other, in
//!   order. A read waits for bytes, and gets the end of input once every
//!   write end is closed; a write waits for room, and fails once every read
//!   end is.
//!
//! - `Unix`: one end of a Unix-domain stream socket pair (socketpair):
//!   two pipes, one each way. Besides bytes, it can pass descriptors
//!   (sendmsg's SCM_RIGHTS): they travel with the bytes sent with them,
//!   and the receiver gets new descriptors for the same things.
//! - `Socket`: a BSD-style socket (TCP or UDP over `net`). It starts
//!   unconnected; bind, listen and connect (syscall's fd calls) make it a
//!   listener, a connection or a bound UDP socket. Reading and writing a
//!   connection are recv and send.
//!
//! - `PtyMaster` / `PtySlave`: a pseudo-terminal's ends (`pty`).
//!
//! `ready` says what a descriptor could do now without waiting, for poll;
//! `POLL_WAKE` is woken whenever that may have changed.
//!
//! A descriptor is an `Fd`, shared: `dup2` and starting a program with it
//! as its stdin or stdout give out more references to the same thing (and
//! the same position in a file), as on Unix.

use alloc::collections::VecDeque;
use alloc::format;
use alloc::string::{String, ToString};
use alloc::sync::Arc;
use alloc::vec::Vec;
use core::sync::atomic::{AtomicU64, AtomicUsize, Ordering};
use crate::filesys::fs_ipc::{fs_call, fs_call_as, FsRequest, FsResponse};
use crate::users::Uid;
use crate::process::Console;
use crate::scheduler::{self, wait::WaitQueue};
use crate::std::lock::irq_mutex::IrqMutex;

pub type Fd = Arc<Object>;

/// How much a pipe holds before writes wait.
pub const PIPE_CAPACITY: usize = 64 * 1024;

// open() flags, as in the libc's fcntl.h (Linux's values).
pub const O_ACCMODE: u64 = 3;
pub const O_RDONLY: u64 = 0;
pub const O_WRONLY: u64 = 1;
pub const O_CREAT: u64 = 0o100;
pub const O_EXCL: u64 = 0o200;
pub const O_TRUNC: u64 = 0o1000;
pub const O_APPEND: u64 = 0o2000;

pub enum Object {
    Console,
    Null,
    /// /dev/urandom (and /dev/random): reads give the kernel's random
    /// bytes (ChaCha20, see `rand`); writes are thrown away.
    Random,
    File(IrqMutex<OpenFile>),
    PipeRead(Arc<Pipe>),
    PipeWrite(Arc<Pipe>),
    /// A Unix-domain socket: reads come from `rx`, writes go to `tx`.
    Unix { rx: Arc<Pipe>, tx: Arc<Pipe> },
    Socket(IrqMutex<Socket>),
    /// A pseudo-terminal's two ends (see `pty`).
    PtyMaster(Arc<crate::pty::Pty>),
    PtySlave(Arc<crate::pty::Pty>),
}

/// What a socket descriptor is, so far.
pub enum Socket {
    /// A TCP socket, not yet listening or connected; `port` is what bind
    /// gave it (0: any).
    Tcp { port: u16 },
    Listener(crate::net::ListenerRef),
    Conn(crate::net::ConnRef),
    /// A UDP socket: open once bound or first sent from, with the address
    /// connect gave it, if any.
    Udp { sock: Option<crate::net::SockRef>, port: u16, peer: Option<(String, u16)> },
}

// poll's event bits (Linux's).
pub const POLLIN: u16 = 0x1;
pub const POLLOUT: u16 = 0x4;
pub const POLLERR: u16 = 0x8;
pub const POLLHUP: u16 = 0x10;
pub const POLLNVAL: u16 = 0x20;

/// Woken when any descriptor may have become ready: pipes, sockets.
pub static POLL_WAKE: WaitQueue = WaitQueue::new();

pub struct OpenFile {
    /// Who opened it: it's written back as them, even after they've gone.
    uid: Uid,
    cwd: String,
    path: String,
    data: Vec<u8>,
    pos: usize,
    readable: bool,
    writable: bool,
    append: bool,
    /// Changed since it was read: write it back.
    dirty: bool,
}

pub struct Pipe {
    buf: IrqMutex<VecDeque<u8>>,
    readers: AtomicUsize,
    writers: AtomicUsize,
    /// Woken when bytes go in or come out, or an end closes.
    changed: WaitQueue,
    /// How many bytes have gone in and come out, ever (changed with
    /// `buf` locked): where in the stream each of `rights` is.
    pushed: AtomicU64,
    popped: AtomicU64,
    /// Descriptors sent through it (a Unix socket's), each with where in
    /// the stream the bytes sent with them start. Locked after `buf`.
    rights: IrqMutex<VecDeque<(u64, Vec<Fd>)>>,
}

impl Pipe {
    /// Wakes its readers and writers, and poll.
    fn wake(&self) {
        self.changed.wake_all();
        POLL_WAKE.wake_all();
    }
}

/// A new socket descriptor: TCP if `tcp`, else UDP.
pub fn socket(tcp: bool) -> Fd {
    let s = if tcp { Socket::Tcp { port: 0 } } else { Socket::Udp { sock: None, port: 0, peer: None } };
    Arc::new(Object::Socket(IrqMutex::new(s)))
}

/// What's left of the line the foreground program is reading from the
/// console, if it asked for less than a whole line.
static CONSOLE_PENDING: IrqMutex<Vec<u8>> = IrqMutex::new(Vec::new());

/// Drops console input typed but not yet read (tcflush, TCSAFLUSH).
pub fn flush_console_input() {
    CONSOLE_PENDING.lock().clear();
    crate::drivers::uart::drain_input();
}

fn fs_error(response: FsResponse) -> String {
    match response {
        FsResponse::Err(e) => e.to_string(),
        _ => String::from("unexpected response from the filesystem"),
    }
}

/// Opens `path` (relative to `cwd`) with open()'s `flags`.
pub fn open(cwd: String, path: &str, flags: u64) -> Result<Fd, String> {
    // /dev/null isn't on the disk, but Unix software expects it (erts
    // opens it until it gets one, to make sure fds 0-2 exist).
    match crate::filesys::perms::normalize(&cwd, path).as_str() {
        "/dev/null" => return Ok(null()),
        "/dev/urandom" | "/dev/random" => return Ok(Arc::new(Object::Random)),
        _ => {}
    }
    let access = flags & O_ACCMODE;
    let (readable, writable) = (access != O_WRONLY, access != O_RDONLY);
    let uid = crate::scheduler::current_uid();
    let existing = match fs_call(FsRequest::Read { cwd: cwd.clone(), path: String::from(path) }) {
        FsResponse::Data(data) => Some(data),
        FsResponse::Err(crate::filesys::backend::FsError::NotFound) => None,
        e => return Err(fs_error(e)),
    };
    if existing.is_some() && flags & O_CREAT != 0 && flags & O_EXCL != 0 {
        return Err(format!("{}: {}", path, crate::filesys::backend::FsError::AlreadyExists));
    }
    if existing.is_none() && flags & O_CREAT == 0 {
        return Err(format!("{}: {}", path, crate::filesys::backend::FsError::NotFound));
    }
    // Say so now, not when it's written back.
    if writable && existing.is_some() {
        if let FsResponse::Err(e) = fs_call(FsRequest::MayWrite { cwd: cwd.clone(), path: String::from(path) }) {
            return Err(e.to_string());
        }
    }
    let truncate = writable && flags & O_TRUNC != 0;
    let data = match existing {
        Some(data) if !truncate => data,
        _ => {
            // A new or emptied file shows up as one straight away.
            if !writable {
                return Err(format!("{}: can't create a file opened only for reading", path));
            }
            match fs_call(FsRequest::Write { cwd: cwd.clone(), path: String::from(path), data: Vec::new() }) {
                FsResponse::Ok => Vec::new(),
                e => return Err(fs_error(e)),
            }
        }
    };
    Ok(Arc::new(Object::File(IrqMutex::new(OpenFile {
        uid,
        cwd,
        path: String::from(path),
        data,
        pos: 0,
        readable,
        writable,
        append: flags & O_APPEND != 0,
        dirty: false,
    }))))
}

fn new_pipe() -> Arc<Pipe> {
    Arc::new(Pipe {
        buf: IrqMutex::new(VecDeque::new()),
        readers: AtomicUsize::new(1),
        writers: AtomicUsize::new(1),
        changed: WaitQueue::new(),
        pushed: AtomicU64::new(0),
        popped: AtomicU64::new(0),
        rights: IrqMutex::new(VecDeque::new()),
    })
}

/// A new pipe: (read end, write end).
pub fn pipe() -> (Fd, Fd) {
    let pipe = new_pipe();
    (Arc::new(Object::PipeRead(pipe.clone())), Arc::new(Object::PipeWrite(pipe)))
}

/// A new pair of connected Unix-domain stream sockets (socketpair).
pub fn unix_pair() -> (Fd, Fd) {
    let (a_to_b, b_to_a) = (new_pipe(), new_pipe());
    (Arc::new(Object::Unix { rx: b_to_a.clone(), tx: a_to_b.clone() }), Arc::new(Object::Unix { rx: a_to_b, tx: b_to_a }))
}

/// Reads from `pipe` (see `Object::read`). With `rights`, it also takes
/// the descriptors sent with the bytes it reads; without, they're
/// dropped. A read stops where the bytes of the next sendmsg with
/// descriptors start, so those arrive with their own bytes.
fn pipe_read(pipe: &Pipe, buf: &mut [u8], wait: bool, rights: Option<&mut Vec<Fd>>) -> Result<Option<usize>, String> {
    let has_data = || !pipe.buf.lock().is_empty() || pipe.writers.load(Ordering::Acquire) == 0 || scheduler::current_killed();
    if wait {
        pipe.changed.wait_until(has_data);
    }
    let mut n = 0;
    let (mut taken, mut stale) = (Vec::new(), Vec::new());
    {
        let mut b = pipe.buf.lock();
        let start = pipe.popped.load(Ordering::Acquire);
        let mut limit = buf.len();
        {
            let mut r = pipe.rights.lock();
            while r.front().is_some_and(|&(at, _)| at <= start) {
                let (at, fds) = r.pop_front().unwrap();
                // Ones whose bytes were read already are left behind
                // (and closed below, outside the locks, like the rest).
                if at == start {
                    taken.extend(fds);
                } else {
                    stale.extend(fds);
                }
            }
            if let Some(&(at, _)) = r.front() {
                limit = limit.min((at - start) as usize);
            }
        }
        while n < limit {
            let Some(byte) = b.pop_front() else { break };
            buf[n] = byte;
            n += 1;
        }
        pipe.popped.fetch_add(n as u64, Ordering::AcqRel);
    }
    drop(stale);
    if let Some(rights) = rights {
        rights.extend(taken);
    }
    if n > 0 {
        pipe.wake();
        return Ok(Some(n));
    }
    if pipe.writers.load(Ordering::Acquire) == 0 || wait {
        return Ok(Some(0));
    }
    Ok(None)
}

/// Writes to `pipe` (see `Object::write`), sending `rights` with the
/// first of the bytes.
fn pipe_write(pipe: &Pipe, data: &[u8], wait: bool, mut rights: Option<Vec<Fd>>) -> Result<Option<usize>, String> {
    let mut done = 0;
    loop {
        if pipe.readers.load(Ordering::Acquire) == 0 {
            return if done > 0 { Ok(Some(done)) } else { Err(String::from("nothing reads from that pipe any more")) };
        }
        {
            let mut b = pipe.buf.lock();
            let n = (PIPE_CAPACITY - b.len().min(PIPE_CAPACITY)).min(data.len() - done);
            if n > 0 {
                if let Some(fds) = rights.take() {
                    pipe.rights.lock().push_back((pipe.pushed.load(Ordering::Acquire), fds));
                }
            }
            b.extend(&data[done..done + n]);
            pipe.pushed.fetch_add(n as u64, Ordering::AcqRel);
            done += n;
        }
        pipe.wake();
        if done == data.len() || !wait || scheduler::current_killed() {
            return Ok(if done == 0 && !wait { None } else { Some(done) });
        }
        pipe.changed.wait_until(|| {
            pipe.buf.lock().len() < PIPE_CAPACITY || pipe.readers.load(Ordering::Acquire) == 0 || scheduler::current_killed()
        });
    }
}

pub fn console() -> Fd {
    Arc::new(Object::Console)
}

pub fn null() -> Fd {
    Arc::new(Object::Null)
}

impl Object {
    /// An open file's absolute path (case as it was opened with).
    pub fn file_path(&self) -> Option<String> {
        match self {
            Object::File(file) => {
                let file = file.lock();
                Some(crate::filesys::perms::absolute(&file.cwd, &file.path))
            }
            _ => None,
        }
    }

    /// For an open file that may be read: calls `f` with its absolute path
    /// (as `perms::normalize` gives it) and its contents. None otherwise.
    pub fn with_file_contents<R>(&self, f: impl FnOnce(&str, &[u8]) -> R) -> Option<R> {
        match self {
            Object::File(file) => {
                let file = file.lock();
                if !file.readable {
                    return None;
                }
                let path = crate::filesys::perms::normalize(&file.cwd, &file.path);
                Some(f(&path, &file.data))
            }
            _ => None,
        }
    }

    /// Reads into `buf`: Some(0) at the end of input, None if `wait` is
    /// false and nothing has come in yet.
    pub fn read(&self, buf: &mut [u8], wait: bool) -> Result<Option<usize>, String> {
        if buf.is_empty() {
            return Ok(Some(0));
        }
        match self {
            Object::Null => Ok(Some(0)),
            Object::Random => {
                crate::rand::fill(buf);
                Ok(Some(buf.len()))
            }
            Object::Console => {
                if crate::process::console() != Some(Console::Foreground) {
                    return Ok(Some(0));
                }
                let mode = crate::tty::get();
                if mode.lflag & crate::tty::ICANON == 0 && CONSOLE_PENDING.lock().is_empty() {
                    return Ok(crate::drivers::uart::read_raw(buf, &mode, wait, scheduler::current_killed));
                }
                if CONSOLE_PENDING.lock().is_empty() {
                    if !wait {
                        return Ok(None);
                    }
                    // None: killed while waiting (Ctrl+C), which ends it.
                    crate::drivers::uart::take_end_of_input();
                    let uart = crate::drivers::uart::Uart {};
                    let line = if mode.echo() { uart.read_s_unless(scheduler::current_killed) } else { uart.read_secret_unless(scheduler::current_killed) };
                    let Some(line) = line else { return Ok(Some(0)) };
                    if crate::drivers::uart::take_end_of_input() {
                        return Ok(Some(0));
                    }
                    let mut pending = CONSOLE_PENDING.lock();
                    pending.extend_from_slice(line.as_bytes());
                    pending.push(b'\n');
                }
                let mut pending = CONSOLE_PENDING.lock();
                let n = pending.len().min(buf.len());
                buf[..n].copy_from_slice(&pending[..n]);
                pending.drain(..n);
                Ok(Some(n))
            }
            Object::File(file) => {
                let mut f = file.lock();
                if !f.readable {
                    return Err(String::from("not open for reading"));
                }
                let start = f.pos.min(f.data.len());
                let n = (f.data.len() - start).min(buf.len());
                buf[..n].copy_from_slice(&f.data[start..start + n]);
                f.pos = start + n;
                Ok(Some(n))
            }
            Object::PipeRead(pipe) | Object::Unix { rx: pipe, .. } => pipe_read(pipe, buf, wait, None),
            Object::PipeWrite(_) => Err(String::from("that's a pipe's write end")),
            Object::PtyMaster(pty) => pty.master_read(buf, wait),
            Object::PtySlave(pty) => pty.slave_read(buf, wait),
            Object::Socket(sock) => {
                let conn = match &*sock.lock() {
                    Socket::Conn(c) => Some(c.clone()),
                    Socket::Udp { sock: Some(u), .. } => return self.recv_datagram(u.clone(), buf, wait).map(|r| r.map(|(n, _)| n)),
                    _ => None,
                };
                let Some(conn) = conn else { return Err(String::from("socket not connected")) };
                crate::net::conn_recv(&conn, buf, if wait { crate::net::Wait::Forever } else { crate::net::Wait::No })
            }
        }
    }

    /// Takes a datagram from UDP socket `u` into `buf` (cut short if it's
    /// longer): its length and who sent it.
    pub fn recv_datagram(&self, u: crate::net::SockRef, buf: &mut [u8], wait: bool) -> Result<Option<(usize, core::net::SocketAddr)>, String> {
        match crate::net::sock_recv(&u, if wait { crate::net::Wait::Forever } else { crate::net::Wait::No })? {
            Some(d) => {
                let n = d.data.len().min(buf.len());
                buf[..n].copy_from_slice(&d.data[..n]);
                Ok(Some((n, d.from)))
            }
            None => Ok(None),
        }
    }

    /// Writes `data`: how much went, or None if `wait` is false and none
    /// of it could go yet. A waiting write only returns early if its
    /// program is killed.
    pub fn write(&self, data: &[u8], wait: bool) -> Result<Option<usize>, String> {
        match self {
            Object::Null | Object::Random => Ok(Some(data.len())),
            Object::Console => {
                crate::drivers::uart::console_write(data);
                Ok(Some(data.len()))
            }
            Object::File(file) => {
                let mut f = file.lock();
                if !f.writable {
                    return Err(String::from("not open for writing"));
                }
                if f.append {
                    f.pos = f.data.len();
                }
                let pos = f.pos;
                let end = pos + data.len();
                if end > f.data.len() {
                    f.data.resize(end, 0);
                }
                f.data[pos..end].copy_from_slice(data);
                f.pos = end;
                f.dirty = true;
                Ok(Some(data.len()))
            }
            Object::PipeWrite(pipe) | Object::Unix { tx: pipe, .. } => pipe_write(pipe, data, wait, None),
            Object::PipeRead(_) => Err(String::from("that's a pipe's read end")),
            Object::PtyMaster(pty) => Ok(Some(pty.master_write(data))),
            Object::PtySlave(pty) => pty.slave_write(data, wait),
            Object::Socket(sock) => {
                let target = match &*sock.lock() {
                    Socket::Conn(c) => Ok(c.clone()),
                    Socket::Udp { peer: Some((host, port)), .. } => Err((host.clone(), *port)),
                    _ => return Err(String::from("socket not connected")),
                };
                match target {
                    Ok(conn) if wait => crate::net::conn_send(&conn, data).map(Some),
                    Ok(conn) => crate::net::conn_send_nowait(&conn, data).map(|n| if n == 0 && !data.is_empty() { None } else { Some(n) }),
                    Err((host, port)) => self.send_datagram(&host, port, data).map(|()| Some(data.len())),
                }
            }
        }
    }

    /// Sends `data` as one datagram from this UDP socket (opening it on
    /// its bound port first, if it isn't yet) to `host:port`.
    pub fn send_datagram(&self, host: &str, port: u16, data: &[u8]) -> Result<(), String> {
        let Object::Socket(sock) = self else { return Err(String::from("not a socket")) };
        let (opened, local) = match &*sock.lock() {
            Socket::Udp { sock, port, .. } => (sock.clone(), *port),
            _ => return Err(String::from("not a UDP socket")),
        };
        let u = match opened {
            Some(u) => u,
            None => {
                let u = crate::net::sock_open(local, None)?;
                if let Socket::Udp { sock: slot, .. } = &mut *sock.lock() {
                    *slot = Some(u.clone());
                }
                u
            }
        };
        crate::net::sock_send(&u, host, port, data)
    }

    /// For poll: which of POLLIN, POLLOUT, POLLERR and POLLHUP hold now.
    pub fn ready(&self) -> u16 {
        fn read_ready(pipe: &Pipe) -> u16 {
            let mut r = 0;
            if !pipe.buf.lock().is_empty() {
                r |= POLLIN;
            }
            if pipe.writers.load(Ordering::Acquire) == 0 {
                r |= POLLIN | POLLHUP;
            }
            r
        }
        fn write_ready(pipe: &Pipe) -> u16 {
            if pipe.readers.load(Ordering::Acquire) == 0 {
                POLLERR | POLLOUT
            } else if pipe.buf.lock().len() < PIPE_CAPACITY {
                POLLOUT
            } else {
                0
            }
        }
        match self {
            Object::Null | Object::Random | Object::File(_) => POLLIN | POLLOUT,
            Object::Console => {
                // Only the foreground program gets input; for anyone else
                // the console is at its end, which reads at once. A line
                // is read as it's typed, so in canonical mode it's always
                // ready; raw, only once bytes are waiting.
                let raw = !crate::tty::canonical() && crate::process::console() == Some(Console::Foreground);
                if raw && CONSOLE_PENDING.lock().is_empty() && !crate::drivers::uart::input_available() {
                    POLLOUT
                } else {
                    POLLOUT | POLLIN
                }
            }
            Object::PipeRead(pipe) => read_ready(pipe),
            Object::PipeWrite(pipe) => write_ready(pipe),
            Object::Unix { rx, tx } => read_ready(rx) | write_ready(tx),
            Object::PtyMaster(pty) => pty.master_ready(),
            Object::PtySlave(pty) => pty.slave_ready(),
            Object::Socket(sock) => match &*sock.lock() {
                Socket::Tcp { .. } => POLLOUT | POLLHUP,
                Socket::Listener(l) => if crate::net::listen_ready(l) { POLLIN } else { 0 },
                Socket::Conn(c) => {
                    let (r, w, over) = crate::net::conn_ready(c);
                    (if r { POLLIN } else { 0 }) | (if w { POLLOUT } else { 0 }) | (if over { POLLHUP } else { 0 })
                }
                Socket::Udp { sock, .. } => POLLOUT | if sock.as_ref().is_some_and(|u| crate::net::sock_ready(u)) { POLLIN } else { 0 },
            },
        }
    }

    /// sendmsg on a Unix socket: writes `data` with `rights` (descriptors
    /// the receiver gets copies of) going along with its first byte.
    pub fn send_with_rights(&self, data: &[u8], rights: Vec<Fd>, wait: bool) -> Result<Option<usize>, String> {
        let Object::Unix { tx, .. } = self else { return Err(String::from("only Unix sockets pass descriptors")) };
        if data.is_empty() {
            return Err(String::from("descriptors need at least a byte to go with"));
        }
        pipe_write(tx, data, wait, Some(rights))
    }

    /// recvmsg on a Unix socket: reads, and adds the descriptors sent with
    /// what it read to `rights`.
    pub fn recv_with_rights(&self, buf: &mut [u8], wait: bool, rights: &mut Vec<Fd>) -> Result<Option<usize>, String> {
        let Object::Unix { rx, .. } = self else { return self.read(buf, wait) };
        pipe_read(rx, buf, wait, Some(rights))
    }

    /// Moves a file's position: `whence` 0 from the start, 1 from where it
    /// is, 2 from the end. Returns the new position.
    pub fn seek(&self, offset: i64, whence: u64) -> Result<u64, String> {
        let Object::File(file) = self else { return Err(String::from("only files can seek")) };
        let mut f = file.lock();
        let base = match whence {
            0 => 0,
            1 => f.pos as i64,
            2 => f.data.len() as i64,
            _ => return Err(String::from("bad whence")),
        };
        let pos = base.checked_add(offset).filter(|&p| p >= 0).ok_or_else(|| String::from("bad offset"))?;
        f.pos = pos as usize;
        Ok(pos as u64)
    }

    /// Makes an open file `len` bytes long, cutting it or adding zeros.
    pub fn truncate(&self, len: usize) -> Result<(), String> {
        let Object::File(file) = self else { return Err(String::from("only files can be truncated")) };
        let mut f = file.lock();
        if !f.writable {
            return Err(String::from("not open for writing"));
        }
        f.data.resize(len, 0);
        f.dirty = true;
        Ok(())
    }

    /// (kind, size, owner) for fstat: one of syscall's `STAT_*` kinds, a
    /// file's size (as it is now, in memory), and who opened it.
    pub fn stat(&self) -> (u32, u64, Uid) {
        use crate::syscall::{STAT_CONSOLE, STAT_FILE, STAT_NULL, STAT_PIPE};
        match self {
            Object::Console | Object::PtyMaster(_) | Object::PtySlave(_) => (STAT_CONSOLE, 0, scheduler::current_uid()),
            Object::Null | Object::Random => (STAT_NULL, 0, scheduler::current_uid()),
            Object::File(file) => {
                let f = file.lock();
                (STAT_FILE, f.data.len() as u64, f.uid)
            }
            Object::PipeRead(_) | Object::PipeWrite(_) => (STAT_PIPE, 0, scheduler::current_uid()),
            Object::Socket(_) | Object::Unix { .. } => (crate::syscall::STAT_SOCKET, 0, scheduler::current_uid()),
        }
    }

    pub fn is_console(&self) -> bool {
        matches!(self, Object::Console)
    }

    /// The pseudo-terminal it's an end of, if it is one.
    pub fn pty(&self) -> Option<&Arc<crate::pty::Pty>> {
        match self {
            Object::PtyMaster(pty) | Object::PtySlave(pty) => Some(pty),
            _ => None,
        }
    }

    /// Whether it's a terminal: the console or a pty (isatty).
    pub fn is_terminal(&self) -> bool {
        self.is_console() || self.pty().is_some()
    }

    /// Writes a changed file back to the disk now.
    pub fn flush(&self) -> Result<(), String> {
        let Object::File(file) = self else { return Ok(()) };
        let (uid, cwd, path, data) = {
            let mut f = file.lock();
            if !f.dirty {
                return Ok(());
            }
            f.dirty = false;
            (f.uid, f.cwd.clone(), f.path.clone(), f.data.clone())
        };
        match fs_call_as(uid, FsRequest::Write { cwd, path: path.clone(), data }) {
            FsResponse::Ok => Ok(()),
            e => Err(fs_error(e)),
        }
    }
}

impl Drop for Object {
    fn drop(&mut self) {
        match self {
            Object::File(_) => if let Err(e) = self.flush() {
                log::warn!("writing back {}", e);
            },
            Object::PipeRead(pipe) => {
                pipe.readers.fetch_sub(1, Ordering::AcqRel);
                pipe.wake();
            }
            Object::Unix { rx, tx } => {
                // Nobody can receive what's still in flight to it now.
                rx.readers.fetch_sub(1, Ordering::AcqRel);
                let left = core::mem::take(&mut *rx.rights.lock());
                drop(left);
                rx.wake();
                tx.writers.fetch_sub(1, Ordering::AcqRel);
                tx.wake();
            }
            Object::PipeWrite(pipe) => {
                pipe.writers.fetch_sub(1, Ordering::AcqRel);
                pipe.wake();
            }
            Object::Socket(sock) => match &*sock.lock() {
                Socket::Conn(c) => crate::net::conn_close(c),
                Socket::Listener(l) => crate::net::listen_close(l),
                Socket::Udp { sock: Some(u), .. } => crate::net::sock_close(u),
                _ => {}
            },
            Object::PtyMaster(pty) => pty.master_closed(),
            Object::PtySlave(pty) => pty.slave_closed(),
            Object::Console | Object::Null | Object::Random => {}
        }
    }
}

#[cfg(feature = "test")]
pub mod tests {
    use super::*;

    fn test_pipe_passes_bytes_in_order() {
        let (r, w) = pipe();
        assert_eq!(w.write(b"hello ", true), Ok(Some(6)));
        assert_eq!(w.write(b"world", true), Ok(Some(5)));
        let mut buf = [0u8; 4];
        assert_eq!(r.read(&mut buf, true), Ok(Some(4)));
        assert_eq!(&buf, b"hell");
        let mut rest = [0u8; 32];
        assert_eq!(r.read(&mut rest, true), Ok(Some(7)));
        assert_eq!(&rest[..7], b"o world");
    }

    fn test_pipe_read_without_waiting() {
        let (r, w) = pipe();
        let mut buf = [0u8; 8];
        assert_eq!(r.read(&mut buf, false), Ok(None), "nothing written yet");
        w.write(b"x", true).unwrap();
        assert_eq!(r.read(&mut buf, false), Ok(Some(1)));
        drop(w);
        assert_eq!(r.read(&mut buf, false), Ok(Some(0)), "end of input once the write end is closed");
    }

    fn test_pipe_end_of_input_after_buffered_bytes() {
        let (r, w) = pipe();
        w.write(b"last", true).unwrap();
        drop(w);
        let mut buf = [0u8; 8];
        assert_eq!(r.read(&mut buf, true), Ok(Some(4)));
        assert_eq!(r.read(&mut buf, true), Ok(Some(0)));
    }

    fn test_pipe_write_fails_without_readers() {
        let (r, w) = pipe();
        drop(r);
        assert!(w.write(b"lost", true).is_err());
    }

    fn test_pipe_full_write_without_waiting() {
        let (r, w) = pipe();
        let big = alloc::vec![7u8; PIPE_CAPACITY + 100];
        assert_eq!(w.write(&big, false), Ok(Some(PIPE_CAPACITY)), "only what fits goes");
        assert_eq!(w.write(b"more", false), Ok(None));
        let mut buf = alloc::vec![0u8; 1000];
        assert_eq!(r.read(&mut buf, true), Ok(Some(1000)));
        assert_eq!(w.write(b"more", false), Ok(Some(4)));
    }

    fn test_shared_pipe_end_closes_with_its_last_reference() {
        let (r, w) = pipe();
        let w2 = w.clone();
        drop(w);
        let mut buf = [0u8; 8];
        assert_eq!(r.read(&mut buf, false), Ok(None), "a copy of the write end is still open");
        drop(w2);
        assert_eq!(r.read(&mut buf, false), Ok(Some(0)));
    }

    fn test_null_reads_nothing_and_takes_everything() {
        let n = null();
        let mut buf = [0u8; 8];
        assert_eq!(n.read(&mut buf, true), Ok(Some(0)));
        assert_eq!(n.write(b"gone", true), Ok(Some(4)));
    }

    pub fn run() {
        crate::test::run_all(&[
            &test_pipe_passes_bytes_in_order,
            &test_pipe_read_without_waiting,
            &test_pipe_end_of_input_after_buffered_bytes,
            &test_pipe_write_fails_without_readers,
            &test_pipe_full_write_without_waiting,
            &test_shared_pipe_end_closes_with_its_last_reference,
            &test_null_reads_nothing_and_takes_everything,
        ]);
    }
}
