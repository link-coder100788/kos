use crate::scheduler::TaskId;
use crate::scheduler::{Request, task::TrapFrame};
use crate::{drivers::uart::Uart, filesys::fs_ipc::{FsRequest, fs_call}, mm::allocator::ALLOCATOR, println, scheduler, sections::{__syscalls_end, __syscalls_start}, loader::caller_cwd, ui::window::{WindowElementDesc, WindowId}};
use crate::process::Console;
use kos_derive::syscall;
use crate::filesys::fs_ipc::FsResponse;
use alloc::format;
use alloc::string::ToString;
use alloc::vec::Vec;

pub type SyscallFn = fn(&mut SyscallContext);

#[repr(C)]
pub struct SyscallEntry {
    pub number: u64,
    pub name: &'static str,
    pub handler: SyscallFn,
}

/// Syscall handlers read their arguments from, and write results into,
/// the caller's saved registers.
pub type SyscallContext = TrapFrame;

/// `svc #9`: give up the rest of the time slice.
pub const SYS_YIELD: u64 = 9;

/// The longest NUL-terminated string a program can pass (titles, labels).
const MAX_CSTR: usize = 4096;

// ---- program memory ------------------------------------------------------------
// Programs pass pointers into their own address space, which is what TTBR0
// holds during their syscalls. Every range is checked against what programs
// have mapped first, so a bad pointer gets an error back instead of making
// the kernel fault (or read kernel memory). Kernel tasks' pointers are
// trusted.

/// Whether the calling program's `ptr..ptr+len` (aligned to `align`) is
/// memory the kernel may write into for it: there, and not mprotect'd
/// read-only (a kernel write to a page the program may only read would
/// fault in the kernel). Kernel callers' pointers are trusted.
fn user_ok(frame: &SyscallContext, ptr: u64, len: usize, align: usize) -> bool {
    !frame.is_user() || (ptr as usize % align == 0 && crate::process::user_range_writable(ptr as usize, len))
}

/// `user_ok` for memory the kernel only reads: it may be read-only.
fn user_readable(frame: &SyscallContext, ptr: u64, len: usize) -> bool {
    !frame.is_user() || crate::process::user_range_ok(ptr as usize, len)
}

fn user_bytes<'a>(frame: &SyscallContext, ptr: u64, len: u64) -> Option<&'a [u8]> {
    if len == 0 {
        return Some(&[]);
    }
    let len = usize::try_from(len).ok()?;
    user_readable(frame, ptr, len).then(|| unsafe { core::slice::from_raw_parts(ptr as *const u8, len) })
}

fn user_bytes_mut<'a>(frame: &SyscallContext, ptr: u64, len: u64) -> Option<&'a mut [u8]> {
    if len == 0 {
        return Some(&mut []);
    }
    let len = usize::try_from(len).ok()?;
    user_ok(frame, ptr, len, 1).then(|| unsafe { core::slice::from_raw_parts_mut(ptr as *mut u8, len) })
}

fn user_str<'a>(frame: &SyscallContext, ptr: u64, len: u64) -> Option<&'a str> {
    core::str::from_utf8(user_bytes(frame, ptr, len)?).ok()
}

/// A NUL-terminated UTF-8 string, without the NUL.
fn user_cstr<'a>(frame: &SyscallContext, ptr: u64) -> Option<&'a str> {
    let mut len = 0;
    loop {
        if len == MAX_CSTR || !user_readable(frame, ptr.checked_add(len as u64)?, 1) {
            return None;
        }
        if unsafe { *((ptr as usize + len) as *const u8) } == 0 {
            break;
        }
        len += 1;
    }
    user_str(frame, ptr, len as u64)
}

/// Copies as much of `data` as fits into the caller's buffer at `ptr`
/// (`max` bytes; 0 just asks the size), and returns `data`'s full length,
/// or u64::MAX if the buffer isn't the caller's.
fn copy_out(frame: &SyscallContext, ptr: u64, max: u64, data: &[u8]) -> u64 {
    let Some(buf) = user_bytes_mut(frame, ptr, max) else { return u64::MAX };
    let n = data.len().min(buf.len());
    buf[..n].copy_from_slice(&data[..n]);
    data.len() as u64
}

/// Records why a call failed, for `last_error`, and returns -1.
fn fail(why: &str) -> u64 {
    crate::process::set_error(why);
    u64::MAX
}

// ---- console -------------------------------------------------------------------

/// Whether the caller's output should reach the console: not for programs
/// started with `bg`.
fn may_print() -> bool {
    crate::process::console() != Some(Console::Detached)
}

/// `exit(status)`. The program's files are closed (and written back)
/// before it ends.
#[syscall(0)]
pub fn syscall_exit(frame: &mut SyscallContext) {
    // Every thread of the program ends with it.
    crate::process::set_exit_status(frame[0] as i32);
    crate::process::exit_all_threads();
    drop(crate::process::fd_take_all());
    frame.request = Request::Exit as u64;
}

/// Writes to the caller's stdout; a kernel task's go to the console.
fn write_stdout(bytes: &[u8]) {
    match crate::process::fd_get(1) {
        Some(out) => { let _ = out.write(bytes, true); }
        None if crate::process::console().is_none() => crate::drivers::uart::console_write(bytes),
        None => {}
    }
}

#[syscall(1)]
pub fn syscall_write_byte(frame: &mut SyscallContext) {
    write_stdout(&[frame.regs[0] as u8]);
}

#[syscall(2)]
pub fn syscall_write_bytes(frame: &mut SyscallContext) {
    // Returns nothing: the libc doesn't expect x0 to change.
    if let Some(bytes) = user_bytes(frame, frame[0], frame[1]) {
        write_stdout(bytes);
    }
}

/// Reads a line from stdin, without its newline: its length, or u64::MAX
/// at the end of the input (a pipe or file's, or Ctrl+D on the console).
/// A line longer than the buffer is cut short.
#[syscall(3)]
pub fn syscall_read_line(frame: &mut SyscallContext) {
    let Some(buf) = user_bytes_mut(frame, frame[0], frame[1]) else { frame[0] = u64::MAX; return };
    let Some(stdin) = crate::process::fd_get(0) else { frame[0] = u64::MAX; return };
    if stdin.is_console() {
        // Only a program started with `run` has the console: the shell is
        // waiting for it to finish, so it can read the console directly.
        // Anyone else gets no input.
        if crate::process::console() != Some(Console::Foreground) {
            frame[0] = 0;
            return;
        }
        crate::drivers::uart::take_end_of_input();
        // A line whatever ICANON says, but without echo if that's off (a
        // password).
        let line = if crate::tty::get().echo() {
            Uart {}.read_s_unless(scheduler::current_killed)
        } else {
            Uart {}.read_secret_unless(scheduler::current_killed)
        }.unwrap_or_default();
        if crate::drivers::uart::take_end_of_input() {
            frame[0] = u64::MAX;
            return;
        }
        let len = line.len().min(buf.len());
        buf[..len].copy_from_slice(&line.as_bytes()[..len]);
        frame[0] = len as u64;
        return;
    }
    let (mut len, mut any) = (0, false);
    loop {
        let mut byte = [0u8];
        match stdin.read(&mut byte, true) {
            Ok(Some(1)) => {}
            _ => break,
        }
        any = true;
        if byte[0] == b'\n' {
            break;
        }
        if len < buf.len() {
            buf[len] = byte[0];
            len += 1;
        }
    }
    if len > 0 && buf[len - 1] == b'\r' {
        len -= 1;
    }
    frame[0] = if any { len as u64 } else { u64::MAX };
}

// ---- memory --------------------------------------------------------------------

mod memory {
    use kos_derive::const_unique;

    pub const ALLOC: u64 = 0;     // alloc(size) -> ptr
    pub const ALLOC_N: u64 = 1;   // alloc(size, n) -> alloc(size * n) -> ptr
    pub const ALLOC_Z: u64 = 2;   // alloc(size) -> ptr, zeroed
    pub const ALLOC_N_Z: u64 = 3; // alloc(size, n) -> alloc(size * n) -> ptr, zeroed
    pub const MEM_FREE: u64 = 4;  // the program's free heap
    pub const MEM_TOTAL: u64 = 5; // the program's total heap
    pub const DEALLOC: u64 = 6;   // free(ptr) -> 0, or u64::MAX if ptr isn't the program's
    pub const MEM_SIZE: u64 = 7;  // size(ptr) -> how big the allocation is, or 0
    pub const MMAP: u64 = 8;      // (addr, len, prot, fixed) -> the region's address (see process::mmap)
    pub const MUNMAP: u64 = 9;    // (addr, len) -> 0
    pub const MPROTECT: u64 = 10; // (addr, len, prot) -> 0
    pub const DISCARD: u64 = 11;  // (addr, len) -> 0; its pages read as zeros again
    pub const MAP_FILE: u64 = 12; // (addr, len, fd, offset) -> 0; maps the file's pages, shared copy-on-write, into an mmap'd region (see process::map_file)

    const_unique!(ALLOC, ALLOC_N, ALLOC_Z, ALLOC_N_Z, MEM_FREE, MEM_TOTAL, DEALLOC, MEM_SIZE, MMAP, MUNMAP, MPROTECT, DISCARD, MAP_FILE);
}

/// Programs get heap memory inside their own address space, from
/// `process`; it all goes away with the program. For kernel callers, the
/// sizes are the kernel heap's.
#[syscall(4)]
pub fn syscall_memory(frame: &mut SyscallContext) {
    let syscall_num = frame.regs[16];
    let size = match syscall_num {
        memory::ALLOC | memory::ALLOC_Z => Some(frame.regs[0] as usize),
        memory::ALLOC_N | memory::ALLOC_N_Z => (frame.regs[0] as usize).checked_mul(frame.regs[1] as usize),
        _ => None,
    };
    match syscall_num {
        memory::ALLOC | memory::ALLOC_N | memory::ALLOC_Z | memory::ALLOC_N_Z => {
            let Some(ptr) = size.and_then(crate::process::alloc) else { frame.regs[0] = 0; return; };
            // Freed memory is handed out again, so zero it if asked.
            if matches!(syscall_num, memory::ALLOC_Z | memory::ALLOC_N_Z) {
                unsafe { core::ptr::write_bytes(ptr as *mut u8, 0, size.unwrap()) };
            }
            frame.regs[0] = ptr as u64;
        },
        memory::MEM_FREE | memory::MEM_TOTAL => {
            let (free, total) = crate::process::heap_stats().unwrap_or_else(|| {
                let (_, free, total) = ALLOCATOR.heap_remaining();
                (free as usize, total as usize)
            });
            frame.regs[0] = if syscall_num == memory::MEM_FREE { free } else { total } as u64;
        },
        memory::DEALLOC => {
            let ptr = frame.regs[0] as usize;
            frame.regs[0] = if ptr == 0 || crate::process::free(ptr) { 0 } else { u64::MAX };
        },
        memory::MEM_SIZE => {
            frame.regs[0] = crate::process::alloc_size(frame.regs[0] as usize).unwrap_or(0) as u64;
        },
        memory::MMAP | memory::MUNMAP | memory::MPROTECT | memory::DISCARD => {
            let (addr, len) = (frame.regs[0] as usize, frame.regs[1] as usize);
            let result = match syscall_num {
                memory::MMAP => crate::process::mmap(addr, len, frame.regs[2] as u8, frame.regs[3] != 0).map(|a| a as u64),
                memory::MUNMAP => crate::process::munmap(addr, len).map(|()| 0),
                memory::MPROTECT => crate::process::mprotect(addr, len, frame.regs[2] as u8).map(|()| 0),
                _ => crate::process::mmap_discard(addr, len).map(|()| 0),
            };
            frame.regs[0] = result.unwrap_or_else(fail);
        },
        memory::MAP_FILE => {
            let (addr, len) = (frame.regs[0] as usize, frame.regs[1] as usize);
            frame.regs[0] = crate::process::map_file(frame.regs[2], frame.regs[3] as usize, len, addr).map(|()| 0).unwrap_or_else(fail);
        },
        _ => { log::warn!("memory syscall: unknown sub-command {}", frame[16]); }
    }
}

// ---- files ---------------------------------------------------------------------

mod filesystem {
    use kos_derive::const_unique;

    pub const FS_WRITE: u64 = 0;  // (path, len, data, len) -> 0
    pub const FS_READ: u64 = 1;   // (path, len, buf, max) -> file size
    pub const FS_LIST: u64 = 2;   // (path, len, buf, max) -> listing size
    pub const FS_REMOVE: u64 = 3; // (path, len) -> 0
    pub const FS_MKDIR: u64 = 4;  // (path, len) -> 0
    pub const FS_CWD: u64 = 5;    // (buf, max) -> the current directory's length
    pub const FS_CHMOD: u64 = 6;  // (path, len, read, write) -> 0; each 1 = others may, 0 = may not, -1 = unchanged
    pub const FS_CHOWN: u64 = 7;  // (path, len, uid) -> 0; root only
    pub const FS_ATTRS: u64 = 8;  // (path, len) -> owner uid | others may read << 32 | others may write << 33
    pub const FS_CHDIR: u64 = 9;  // (path, len) -> 0; the calling program's current folder
    pub const FS_STAT: u64 = 10;  // (path, len, *KosStat) -> 0
    pub const FS_RENAME: u64 = 11; // (path, len, to, len) -> 0; replaces a file or empty folder at `to`

    const_unique!(FS_WRITE, FS_READ, FS_LIST, FS_REMOVE, FS_MKDIR, FS_CWD, FS_CHMOD, FS_CHOWN, FS_ATTRS, FS_CHDIR, FS_STAT, FS_RENAME);
}

/// What `stat` and `fstat` fill in: the libc's `struct kos_stat` (sys.h).
#[repr(C)]
pub struct KosStat {
    pub size: u64,
    /// One of the `STAT_*` kinds.
    pub kind: u32,
    pub owner: u32,
    /// 1: others may read; 2: others may write.
    pub flags: u32,
    pub _pad: u32,
}

pub const STAT_FILE: u32 = 1;
pub const STAT_FOLDER: u32 = 2;
pub const STAT_CONSOLE: u32 = 3;
pub const STAT_NULL: u32 = 4;
pub const STAT_PIPE: u32 = 5;
pub const STAT_SOCKET: u32 = 6;

/// Writes `stat` to the program's `ptr`: 0, or a failure if it can't.
fn put_stat(frame: &SyscallContext, ptr: u64, stat: KosStat) -> u64 {
    if !frame.is_user() || !user_ok(frame, ptr, core::mem::size_of::<KosStat>(), 8) {
        return fail("bad buffer");
    }
    unsafe { (ptr as *mut KosStat).write(stat) };
    0
}

/// Files, with paths relative to the calling program's current folder.
/// Errors return u64::MAX, with the reason kept for `last_error`.
#[syscall(5)]
pub fn syscall_filesystem(frame: &mut SyscallContext) {
    let syscall_num = frame.regs[16];
    if syscall_num == filesystem::FS_CWD {
        frame[0] = copy_out(frame, frame[0], frame[1], caller_cwd().as_bytes());
        return;
    }
    let Some(path) = user_str(frame, frame[0], frame[1]) else { frame[0] = fail("bad path"); return };
    let cwd = caller_cwd();
    let path = path.to_string();
    let failed = |op: &str, e: FsResponse| match e {
        FsResponse::Err(e) => { log::debug!("{} {}: {:?}", op, path, e); fail(&e.to_string()) }
        _ => { log::warn!("{} {}: unexpected response", op, path); fail("unexpected response from the filesystem") }
    };
    frame[0] = match syscall_num {
        filesystem::FS_WRITE => {
            let Some(data) = user_bytes(frame, frame[2], frame[3]) else { frame[0] = fail("bad buffer"); return };
            match fs_call(FsRequest::Write { cwd, path: path.clone(), data: data.to_vec() }) {
                FsResponse::Ok => 0,
                e => failed("fs_write", e),
            }
        }
        // Copy at most what fits; return the full size so the caller can
        // tell if it was truncated.
        filesystem::FS_READ => match fs_call(FsRequest::Read { cwd, path: path.clone() }) {
            FsResponse::Data(d) => copy_out(frame, frame[2], frame[3], &d),
            e => failed("fs_read", e),
        },
        // One line per entry: "d\t0\tname" or "f\t<size>\tname".
        filesystem::FS_LIST => match fs_call(FsRequest::List { cwd, path: path.clone() }) {
            FsResponse::Listing(entries) => {
                let mut text = alloc::string::String::new();
                for e in entries.iter().filter(|e| e.name != "." && e.name != "..") {
                    text.push_str(&format!("{}\t{}\t{}\n", if e.is_dir { 'd' } else { 'f' }, e.size, e.name));
                }
                copy_out(frame, frame[2], frame[3], text.as_bytes())
            }
            e => failed("fs_list", e),
        },
        filesystem::FS_REMOVE => match fs_call(FsRequest::Remove { cwd, path: path.clone() }) {
            FsResponse::Ok => 0,
            e => failed("fs_remove", e),
        },
        filesystem::FS_MKDIR => match fs_call(FsRequest::Mkdir { cwd, path: path.clone() }) {
            FsResponse::Ok => 0,
            e => failed("fs_mkdir", e),
        },
        filesystem::FS_CHMOD => {
            let flag = |v: u64| match v as i64 { -1 => None, v => Some(v != 0) };
            match fs_call(FsRequest::Chmod { cwd, path: path.clone(), read: flag(frame[2]), write: flag(frame[3]) }) {
                FsResponse::Ok => 0,
                e => failed("fs_chmod", e),
            }
        }
        filesystem::FS_CHOWN => match fs_call(FsRequest::Chown { cwd, path: path.clone(), uid: frame[2] as crate::users::Uid }) {
            FsResponse::Ok => 0,
            e => failed("fs_chown", e),
        },
        filesystem::FS_ATTRS => match fs_call(FsRequest::Attrs { cwd, path: path.clone() }) {
            FsResponse::Attrs(a) => a.owner as u64 | (a.read as u64) << 32 | (a.write as u64) << 33,
            e => failed("fs_attrs", e),
        },
        filesystem::FS_CHDIR => match fs_call(FsRequest::ChangeDir { cwd, path: path.clone() }) {
            FsResponse::Path(new_cwd) => match crate::process::set_cwd(new_cwd) {
                true => 0,
                false => fail("only programs have a current folder of their own"),
            },
            e => failed("fs_chdir", e),
        },
        filesystem::FS_STAT => match fs_call(FsRequest::Stat { cwd, path: path.clone() }) {
            FsResponse::Stat(entry, attrs) => put_stat(frame, frame[2], KosStat {
                size: entry.size as u64,
                kind: if entry.is_dir { STAT_FOLDER } else { STAT_FILE },
                owner: attrs.owner,
                flags: attrs.read as u32 | (attrs.write as u32) << 1,
                _pad: 0,
            }),
            e => failed("fs_stat", e),
        },
        filesystem::FS_RENAME => {
            let Some(to) = user_str(frame, frame[2], frame[3]) else { frame[0] = fail("bad path"); return };
            match fs_call(FsRequest::Rename { cwd, path: path.clone(), to: to.to_string() }) {
                FsResponse::Ok => 0,
                e => failed("fs_rename", e),
            }
        }
        _ => { log::warn!("filesystem syscall: unknown sub-command {}", syscall_num); u64::MAX }
    };
}

// ---- file descriptors -------------------------------------------------------------

mod fds {
    use kos_derive::const_unique;

    pub const OPEN: u64 = 0;   // (path, len, flags) -> fd
    pub const READ: u64 = 1;   // (fd, buf, max, dont_wait) -> bytes read; 0 = end of input; u64::MAX - 1 = nothing yet
    pub const WRITE: u64 = 2;  // (fd, data, len, dont_wait) -> bytes written; u64::MAX - 1 = no room yet
    pub const CLOSE: u64 = 3;  // (fd) -> 0
    pub const SEEK: u64 = 4;   // (fd, offset, whence) -> the new position
    pub const DUP2: u64 = 5;   // (fd, to) -> to
    pub const DUP: u64 = 6;    // (fd) -> a new fd for the same thing
    pub const PIPE: u64 = 7;   // (int[2]) -> 0; [0] reads what [1] writes
    pub const ISATTY: u64 = 8; // (fd) -> 1 if it's the console, else 0
    pub const FSTAT: u64 = 9;  // (fd, *KosStat) -> 0
    pub const SOCKET: u64 = 10;   // (1 TCP / 2 UDP) -> fd
    pub const BIND: u64 = 11;     // (fd, port) -> 0
    pub const LISTEN: u64 = 12;   // (fd) -> 0
    pub const CONNECT: u64 = 13;  // (fd, IPv4 address, port) -> 0, once connected
    pub const ACCEPT: u64 = 14;   // (fd, from*, dont_wait) -> a new fd; u64::MAX - 1 = none yet
    pub const SENDTO: u64 = 15;   // (fd, data, len, IPv4 address, port) -> bytes sent (UDP: one datagram)
    pub const RECVFROM: u64 = 16; // (fd, buf, max, from*, dont_wait) -> bytes read; u64::MAX - 1 = nothing yet
    pub const SOCKNAME: u64 = 17; // (fd, out*, peer) -> 0; out = {address, port}: ours, or with peer the other end's
    pub const POLL: u64 = 18;     // (struct pollfd*, n, timeout ms or -1) -> how many are ready; u64::MAX - 1 = a signal came
    pub const SHUTDOWN: u64 = 19; // (fd, how) -> 0; any how but SHUT_RD ends a connection's sending
    pub const TRUNCATE: u64 = 20; // (fd, length) -> 0; an open file's length (zeros if it grows)
    pub const TCGETATTR: u64 = 21; // (fd, struct termios*) -> 0; the console's settings (see tty)
    pub const TCSETATTR: u64 = 22; // (fd, const struct termios*, flush) -> 0; flush 1 drops typed input first
    pub const TCFLUSH: u64 = 23;   // (fd) -> 0; drops input typed but not yet read
    pub const SET_CLOEXEC: u64 = 24; // (fd, on) -> 0; whether exec closes it (FD_CLOEXEC)
    pub const GET_CLOEXEC: u64 = 25; // (fd) -> 1 if exec closes it, else 0
    pub const SOCKETPAIR: u64 = 26;  // (int[2]) -> 0; two connected Unix-domain stream sockets
    pub const SENDMSG: u64 = 27;     // (fd, data, len, const int* fds, nfds | dont_wait << 32) -> bytes sent; the fds go with them (SCM_RIGHTS)
    pub const RECVMSG: u64 = 28;     // (fd, buf, max, int fds[max_fds + 1], max_fds | dont_wait << 32) -> bytes read; fds sent with them are added and written to fds, then -1 (or -2 if some didn't fit and were closed)
    pub const OPENPTY: u64 = 29;     // (int[2]) -> 0; a new pseudo-terminal: [0] its master, [1] its slave (see pty)
    pub const TTY_CTL: u64 = 30;     // (fd, op, arg) -> see TTY_*; a terminal's (the console's or a pty's) other settings
    pub const PATH: u64 = 31;        // (fd, buf, max) -> the length of the open file's absolute path (fchmod)

    // TTY_CTL's ops.
    pub const TTY_GET_SIZE: u64 = 0;    // (u16 out[4]) -> 0; rows, columns, x and y pixels
    pub const TTY_SET_SIZE: u64 = 1;    // (const u16[4]) -> 0; the foreground group gets SIGWINCH if it changed
    pub const TTY_GET_FG: u64 = 2;      // -> the foreground process group (tcgetpgrp)
    pub const TTY_SET_FG: u64 = 3;      // (pgid) -> 0 (tcsetpgrp)
    pub const TTY_MAKE_CTTY: u64 = 4;   // -> 0; the calling session leader's controlling terminal from now on (TIOCSCTTY)
    pub const TTY_NUMBER: u64 = 5;      // -> a pty's number (/dev/pts/N); fails for the console

    const_unique!(OPEN, READ, WRITE, CLOSE, SEEK, DUP2, DUP, PIPE, ISATTY, FSTAT, SOCKET, BIND, LISTEN, CONNECT, ACCEPT, SENDTO, RECVFROM, SOCKNAME, POLL, SHUTDOWN, TRUNCATE, TCGETATTR, TCSETATTR, TCFLUSH, SET_CLOEXEC, GET_CLOEXEC, SOCKETPAIR, SENDMSG, RECVMSG, OPENPTY, TTY_CTL, PATH);
}

/// An IPv4 address as a number (a << 24 | b << 16 | c << 8 | d), as text.
fn ipv4_text(addr: u64) -> alloc::string::String {
    let a = addr as u32;
    format!("{}.{}.{}.{}", a >> 24, (a >> 16) & 255, (a >> 8) & 255, a & 255)
}

/// The socket behind descriptor `f`.
fn socket_of(f: &crate::fd::Fd) -> Result<&crate::std::lock::irq_mutex::IrqMutex<crate::fd::Socket>, alloc::string::String> {
    match &**f {
        crate::fd::Object::Socket(s) => Ok(s),
        _ => Err("not a socket".to_string()),
    }
}

/// poll: waits until one of `fds` is ready (or the deadline, or a signal),
/// writing each one's revents. How many are ready, or None for a signal.
fn poll_fds(fds: &mut [[i16; 4]], deadline: Option<u64>) -> Option<u64> {
    use crate::fd::{POLLERR, POLLHUP, POLLNVAL};
    let objects: Vec<Option<crate::fd::Fd>> = fds.iter().map(|p| {
        let fd = p[0] as u16 as u32 | (p[1] as u16 as u32) << 16;
        if (fd as i32) < 0 { None } else { crate::process::fd_get(fd as u64) }
    }).collect();
    let scan = |fds: &mut [[i16; 4]]| -> u64 {
        let mut ready = 0;
        for (p, f) in fds.iter_mut().zip(&objects) {
            let fd = p[0] as u16 as u32 | (p[1] as u16 as u32) << 16;
            let events = p[2] as u16;
            let revents = if (fd as i32) < 0 {
                0
            } else {
                match f {
                    None => POLLNVAL,
                    Some(f) => f.ready() & (events | POLLERR | POLLHUP),
                }
            };
            p[3] = revents as i16;
            if revents != 0 {
                ready += 1;
            }
        }
        ready
    };
    loop {
        let n = scan(fds);
        if n > 0 {
            return Some(n);
        }
        let now = crate::arch::timer::now();
        if deadline.is_some_and(|d| now >= d) || scheduler::current_killed() {
            return Some(0);
        }
        if crate::process::signal_pending() {
            return None;
        }
        // Look again at least every 10 ms, in case something changed
        // without waking POLL_WAKE.
        let slice = crate::arch::timer::deadline_after_ms(10);
        let until = deadline.map_or(slice, |d| d.min(slice));
        crate::fd::POLL_WAKE.wait_until_deadline(Some(until), || {
            objects.iter().zip(fds.iter()).any(|(f, p)| f.as_ref().is_some_and(|f| f.ready() & (p[2] as u16 | POLLERR | POLLHUP) != 0))
                || crate::process::signal_pending() || scheduler::current_killed()
        });
    }
}

/// File descriptors (see `fd`): files, pipes and the console. Only
/// programs have them. Errors return u64::MAX, with the reason kept for
/// `last_error`.
#[syscall(17)]
pub fn syscall_fd(frame: &mut SyscallContext) {
    use crate::process::{fd_add, fd_get, fd_set, fd_take};
    let syscall_num = frame[16];
    let get = |fd: u64| fd_get(fd).ok_or_else(|| alloc::string::String::from("bad file descriptor"));
    let result: Result<u64, alloc::string::String> = match syscall_num {
        fds::OPEN => match user_str(frame, frame[0], frame[1]) {
            Some(path) => crate::fd::open(caller_cwd(), path, frame[2])
                .and_then(|f| fd_add(f).map_err(|_| "too many open files".to_string())),
            None => Err("bad path".to_string()),
        },
        fds::READ => match (get(frame[0]), user_bytes_mut(frame, frame[1], frame[2])) {
            (Ok(f), Some(buf)) => f.read(buf, frame[3] == 0).map(|n| n.map_or(u64::MAX - 1, |n| n as u64)),
            (Err(e), _) => Err(e),
            (_, None) => Err("bad buffer".to_string()),
        },
        fds::WRITE => match (get(frame[0]), user_bytes(frame, frame[1], frame[2])) {
            (Ok(f), Some(data)) => f.write(data, frame[3] == 0).map(|n| n.map_or(u64::MAX - 1, |n| n as u64)),
            (Err(e), _) => Err(e),
            (_, None) => Err("bad buffer".to_string()),
        },
        fds::CLOSE => match fd_take(frame[0]) {
            // The last descriptor for a file writes it back, and says if
            // that failed.
            Some(f) => match alloc::sync::Arc::try_unwrap(f) {
                Ok(object) => object.flush().map(|()| 0),
                Err(_) => Ok(0),
            },
            None => Err("bad file descriptor".to_string()),
        },
        fds::SEEK => get(frame[0]).and_then(|f| f.seek(frame[1] as i64, frame[2])),
        fds::DUP2 => get(frame[0]).and_then(|f| match fd_set(frame[1], f) {
            Ok(old) => { drop(old); Ok(frame[1]) }
            Err(_) => Err("bad file descriptor".to_string()),
        }),
        fds::DUP => get(frame[0]).and_then(|f| fd_add(f).map_err(|_| "too many open files".to_string())),
        fds::SOCKETPAIR => {
            if !user_ok(frame, frame[0], 8, 4) || !frame.is_user() {
                Err("bad buffer".to_string())
            } else {
                let (a, b) = crate::fd::unix_pair();
                match fd_add(a) {
                    Err(_) => Err("too many open files".to_string()),
                    Ok(afd) => match fd_add(b) {
                        Err(_) => { drop(fd_take(afd)); Err("too many open files".to_string()) }
                        Ok(bfd) => {
                            unsafe { (frame[0] as *mut [i32; 2]).write([afd as i32, bfd as i32]) };
                            Ok(0)
                        }
                    },
                }
            }
        }
        fds::SENDMSG => {
            let nfds = (frame[4] & 0xffff_ffff) as usize;
            let dont_wait = frame[4] >> 32 != 0;
            let numbers = if nfds == 0 { Some(&[][..]) } else if nfds <= 64 && user_ok(frame, frame[3], nfds * 4, 4) {
                Some(unsafe { core::slice::from_raw_parts(frame[3] as *const i32, nfds) })
            } else {
                None
            };
            match (get(frame[0]), user_bytes(frame, frame[1], frame[2]), numbers) {
                (Ok(f), Some(data), Some(numbers)) => {
                    let rights: Option<alloc::vec::Vec<_>> = numbers.iter().map(|&n| crate::process::fd_get(n as u64)).collect();
                    match rights {
                        Some(rights) => f.send_with_rights(data, rights, !dont_wait).map(|n| n.map_or(u64::MAX - 1, |n| n as u64)),
                        None => Err("bad file descriptor to send".to_string()),
                    }
                }
                (Err(e), _, _) => Err(e),
                _ => Err("bad buffer".to_string()),
            }
        }
        fds::RECVMSG => {
            let max_fds = (frame[4] & 0xffff_ffff) as usize;
            let dont_wait = frame[4] >> 32 != 0;
            if max_fds > 0 && (max_fds > 64 || !user_ok(frame, frame[3], (max_fds + 1) * 4, 4)) {
                frame[0] = fail("bad descriptor buffer");
                return;
            }
            match (get(frame[0]), user_bytes_mut(frame, frame[1], frame[2])) {
                (Ok(f), Some(buf)) => {
                    let mut rights = alloc::vec::Vec::new();
                    let result = f.recv_with_rights(buf, !dont_wait, &mut rights);
                    // New descriptors for what came, as many as fit; the
                    // rest are closed (MSG_CTRUNC).
                    let mut numbers = alloc::vec::Vec::new();
                    let mut dropped = false;
                    for r in rights.into_iter() {
                        if numbers.len() == max_fds {
                            dropped = true;
                            continue;
                        }
                        match fd_add(r) {
                            Ok(n) => numbers.push(n as i32),
                            Err(_) => dropped = true,
                        }
                    }
                    if max_fds > 0 {
                        numbers.push(if dropped { -2 } else { -1 });
                        let out = unsafe { core::slice::from_raw_parts_mut(frame[3] as *mut i32, max_fds + 1) };
                        out[..numbers.len()].copy_from_slice(&numbers);
                    }
                    result.map(|n| n.map_or(u64::MAX - 1, |n| n as u64))
                }
                (Err(e), _) => Err(e),
                (_, None) => Err("bad buffer".to_string()),
            }
        }
        fds::SET_CLOEXEC => if crate::process::fd_set_cloexec(frame[0], frame[1] != 0) { Ok(0) } else { Err("bad file descriptor".to_string()) },
        fds::GET_CLOEXEC => crate::process::fd_cloexec(frame[0]).map(|c| c as u64).ok_or_else(|| "bad file descriptor".to_string()),
        fds::PIPE => {
            if !user_ok(frame, frame[0], 8, 4) || !frame.is_user() {
                Err("bad buffer".to_string())
            } else {
                let (r, w) = crate::fd::pipe();
                match fd_add(r) {
                    Err(_) => Err("too many open files".to_string()),
                    Ok(rfd) => match fd_add(w) {
                        Err(_) => { drop(fd_take(rfd)); Err("too many open files".to_string()) }
                        Ok(wfd) => {
                            unsafe { (frame[0] as *mut [i32; 2]).write([rfd as i32, wfd as i32]) };
                            Ok(0)
                        }
                    },
                }
            }
        }
        fds::ISATTY => Ok(fd_get(frame[0]).is_some_and(|f| f.is_terminal()) as u64),
        fds::TCGETATTR | fds::TCSETATTR | fds::TCFLUSH => get(frame[0]).and_then(|f| {
            if !f.is_terminal() {
                return Err("not a terminal".to_string());
            }
            let pty = f.pty();
            let size = core::mem::size_of::<crate::tty::Termios>();
            match syscall_num {
                fds::TCGETATTR => {
                    if !user_ok(frame, frame[1], size, 4) || !frame.is_user() {
                        return Err("bad buffer".to_string());
                    }
                    let t = pty.map_or_else(crate::tty::get, |p| p.termios());
                    unsafe { (frame[1] as *mut crate::tty::Termios).write(t) };
                }
                fds::TCSETATTR => {
                    if !user_ok(frame, frame[1], size, 4) || !frame.is_user() {
                        return Err("bad buffer".to_string());
                    }
                    let t = unsafe { (frame[1] as *const crate::tty::Termios).read() };
                    match pty {
                        Some(p) => p.set_termios(&t, frame[2] != 0),
                        None => {
                            if frame[2] != 0 {
                                crate::fd::flush_console_input();
                            }
                            crate::tty::set(&t);
                        }
                    }
                }
                _ => match pty {
                    Some(p) => p.flush_input(),
                    None => crate::fd::flush_console_input(),
                },
            }
            Ok(0)
        }),
        fds::OPENPTY => {
            if !user_ok(frame, frame[0], 8, 4) || !frame.is_user() {
                Err("bad buffer".to_string())
            } else {
                let (m, sl) = crate::pty::open();
                match fd_add(m) {
                    Err(_) => Err("too many open files".to_string()),
                    Ok(mfd) => match fd_add(sl) {
                        Err(_) => { drop(fd_take(mfd)); Err("too many open files".to_string()) }
                        Ok(sfd) => {
                            unsafe { (frame[0] as *mut [i32; 2]).write([mfd as i32, sfd as i32]) };
                            Ok(0)
                        }
                    },
                }
            }
        }
        fds::PATH => get(frame[0]).and_then(|f| {
            let path = f.file_path().ok_or_else(|| "not a file".to_string())?;
            let max = frame[2] as usize;
            if max > 0 {
                if !user_ok(frame, frame[1], max, 1) {
                    return Err("bad buffer".to_string());
                }
                let n = path.len().min(max);
                unsafe { core::ptr::copy_nonoverlapping(path.as_ptr(), frame[1] as *mut u8, n) };
            }
            Ok(path.len() as u64)
        }),
        fds::TTY_CTL => get(frame[0]).and_then(|f| {
            if !f.is_terminal() {
                return Err("not a terminal".to_string());
            }
            let pty = f.pty();
            let (op, arg) = (frame[1], frame[2]);
            match op {
                fds::TTY_GET_SIZE => {
                    if !user_ok(frame, arg, 8, 2) || !frame.is_user() {
                        return Err("bad buffer".to_string());
                    }
                    let size = pty.map_or_else(
                        || {
                            let (rows, cols) = crate::ui::console::size();
                            [rows as u16, cols as u16, 0, 0]
                        },
                        |p| p.winsize(),
                    );
                    unsafe { (arg as *mut [u16; 4]).write(size) };
                    Ok(0)
                }
                fds::TTY_SET_SIZE => {
                    if !user_ok(frame, arg, 8, 2) || !frame.is_user() {
                        return Err("bad buffer".to_string());
                    }
                    let size = unsafe { (arg as *const [u16; 4]).read() };
                    if let Some(p) = pty {
                        p.set_winsize(size);
                    }
                    Ok(0)
                }
                // The console has no groups of its own: it's every
                // program's, and the caller's group is in front.
                fds::TTY_GET_FG => Ok(match pty {
                    Some(p) => p.foreground(),
                    None => crate::process::my_ids().map_or(0, |(_, pgid, _)| pgid),
                }),
                fds::TTY_SET_FG => match pty {
                    Some(p) => p.set_foreground(arg as scheduler::TaskId).map(|()| 0).map_err(|e| e.to_string()),
                    None => Ok(0),
                },
                fds::TTY_MAKE_CTTY => match pty {
                    Some(p) => p.make_controlling().map(|()| 0).map_err(|e| e.to_string()),
                    None => Ok(0),
                },
                fds::TTY_NUMBER => pty.map(|p| p.number as u64).ok_or_else(|| "not a pseudo-terminal".to_string()),
                _ => Err("bad terminal call".to_string()),
            }
        }),
        fds::FSTAT => get(frame[0]).map(|f| {
            let (kind, size, owner) = f.stat();
            put_stat(frame, frame[1], KosStat { size, kind, owner, flags: 0, _pad: 0 })
        }),
        fds::SOCKET => match frame[0] {
            1 | 2 => fd_add(crate::fd::socket(frame[0] == 1)).map_err(|_| "too many open files".to_string()),
            _ => Err("bad socket kind".to_string()),
        },
        fds::BIND => get(frame[0]).and_then(|f| {
            let Ok(want) = u16::try_from(frame[1]) else { return Err("bad port".to_string()) };
            let sock = socket_of(&f)?;
            let mut s = sock.lock();
            match &mut *s {
                crate::fd::Socket::Tcp { port } => { *port = want; Ok(0) }
                crate::fd::Socket::Udp { sock: None, port, .. } => {
                    // Opening it now makes the port taken (and known).
                    *port = want;
                    drop(s);
                    let u = crate::net::sock_open(want, None)?;
                    if let crate::fd::Socket::Udp { sock: slot, .. } = &mut *sock.lock() {
                        *slot = Some(u);
                    }
                    Ok(0)
                }
                _ => Err("socket already bound".to_string()),
            }
        }),
        fds::LISTEN => get(frame[0]).and_then(|f| {
            let sock = socket_of(&f)?;
            let port = match &*sock.lock() {
                crate::fd::Socket::Tcp { port } => *port,
                crate::fd::Socket::Listener(_) => return Ok(0),
                _ => return Err("can't listen on that socket".to_string()),
            };
            let listener = crate::net::listen_open(port, None)?;
            *sock.lock() = crate::fd::Socket::Listener(listener);
            Ok(0)
        }),
        fds::CONNECT => get(frame[0]).and_then(|f| {
            let Ok(port) = u16::try_from(frame[2]) else { return Err("bad port".to_string()) };
            let host = ipv4_text(frame[1]);
            let sock = socket_of(&f)?;
            let tcp = match &mut *sock.lock() {
                crate::fd::Socket::Tcp { .. } => true,
                crate::fd::Socket::Udp { peer, .. } => { *peer = Some((host.clone(), port)); false }
                crate::fd::Socket::Conn(_) => return Err("already connected".to_string()),
                crate::fd::Socket::Listener(_) => return Err("that socket is listening".to_string()),
            };
            if tcp {
                let conn = crate::net::conn_open(&host, port, None)?;
                *sock.lock() = crate::fd::Socket::Conn(conn);
            }
            Ok(0)
        }),
        fds::ACCEPT => get(frame[0]).and_then(|f| {
            let (from, dont_wait) = (frame[1], frame[2] != 0);
            if from != 0 && !user_ok(frame, from, UDP_ADDR_SIZE, 8) {
                return Err("bad address".to_string());
            }
            let sock = socket_of(&f)?;
            let listener = match &*sock.lock() {
                crate::fd::Socket::Listener(l) => l.clone(),
                _ => return Err("socket isn't listening".to_string()),
            };
            match crate::net::listen_accept(&listener, if dont_wait { crate::net::Wait::No } else { crate::net::Wait::Forever })? {
                None => Ok(u64::MAX - 1),
                Some(conn) => {
                    write_peer(from as *mut u64, crate::net::conn_ends(&conn).0);
                    let new = alloc::sync::Arc::new(crate::fd::Object::Socket(crate::std::lock::irq_mutex::IrqMutex::new(crate::fd::Socket::Conn(conn))));
                    fd_add(new).map_err(|_| "too many open files".to_string())
                }
            }
        }),
        fds::SENDTO => match (get(frame[0]), user_bytes(frame, frame[1], frame[2])) {
            (Ok(f), Some(data)) => (|| {
                if matches!(&*f, crate::fd::Object::Unix { .. }) {
                    return f.write(data, true).map(|n| n.map_or(u64::MAX - 1, |n| n as u64));
                }
                let udp = matches!(&*socket_of(&f)?.lock(), crate::fd::Socket::Udp { .. });
                if udp && frame[4] != 0 {
                    let Ok(port) = u16::try_from(frame[4]) else { return Err("bad port".to_string()) };
                    f.send_datagram(&ipv4_text(frame[3]), port, data).map(|()| data.len() as u64)
                } else {
                    f.write(data, true).map(|n| n.map_or(u64::MAX - 1, |n| n as u64))
                }
            })(),
            (Err(e), _) => Err(e),
            (_, None) => Err("bad buffer".to_string()),
        },
        fds::RECVFROM => {
            let (from, dont_wait) = (frame[3], frame[4] != 0);
            if from != 0 && !user_ok(frame, from, UDP_ADDR_SIZE, 8) {
                frame[0] = fail("bad address");
                return;
            }
            match (get(frame[0]), user_bytes_mut(frame, frame[1], frame[2])) {
                (Ok(f), Some(buf)) => (|| {
                    if matches!(&*f, crate::fd::Object::Unix { .. }) {
                        return f.read(buf, !dont_wait).map(|n| {
                            write_peer(from as *mut u64, None);
                            n.map_or(u64::MAX - 1, |n| n as u64)
                        });
                    }
                    let (udp, peer) = match &*socket_of(&f)?.lock() {
                        crate::fd::Socket::Udp { sock, .. } => (sock.clone(), None),
                        crate::fd::Socket::Conn(c) => (None, crate::net::conn_ends(c).0),
                        _ => (None, None),
                    };
                    match udp {
                        Some(u) => f.recv_datagram(u, buf, !dont_wait).map(|r| match r {
                            Some((n, who)) => { write_peer(from as *mut u64, Some(who)); n as u64 }
                            None => u64::MAX - 1,
                        }),
                        None => f.read(buf, !dont_wait).map(|n| {
                            write_peer(from as *mut u64, peer);
                            n.map_or(u64::MAX - 1, |n| n as u64)
                        }),
                    }
                })(),
                (Err(e), _) => Err(e),
                (_, None) => Err("bad buffer".to_string()),
            }
        }
        fds::SOCKNAME => get(frame[0]).and_then(|f| {
            if !user_ok(frame, frame[1], UDP_ADDR_SIZE, 8) {
                return Err("bad address".to_string());
            }
            let peer = frame[2] != 0;
            let me = |port: u16| {
                let ip = crate::net::status().address.map(|c| c.address().octets()).unwrap_or([0; 4]);
                Some(core::net::SocketAddr::V4(core::net::SocketAddrV4::new(ip.into(), port)))
            };
            let addr = match &*socket_of(&f)?.lock() {
                crate::fd::Socket::Tcp { port } => if peer { None } else { me(*port) },
                crate::fd::Socket::Listener(l) => if peer { None } else { me(crate::net::listen_port(l)) },
                crate::fd::Socket::Conn(c) => {
                    let (who, port) = crate::net::conn_ends(c);
                    if peer { who } else { me(port) }
                }
                crate::fd::Socket::Udp { sock, port, peer: to } => if peer {
                    to.as_ref().and_then(|(h, p)| h.parse::<core::net::Ipv4Addr>().ok().map(|ip| core::net::SocketAddr::V4(core::net::SocketAddrV4::new(ip, *p))))
                } else {
                    me(sock.as_ref().map_or(*port, |u| crate::net::sock_port(u)))
                },
            };
            match addr {
                Some(a) => { write_peer(frame[1] as *mut u64, Some(a)); Ok(0) }
                None => Err("socket not connected".to_string()),
            }
        }),
        fds::POLL => {
            let n = frame[1] as usize;
            if n > 1024 || (n > 0 && !user_ok(frame, frame[0], n * 8, 4)) {
                Err("bad poll array".to_string())
            } else {
                let fds = if n == 0 { &mut [][..] } else { unsafe { core::slice::from_raw_parts_mut(frame[0] as *mut [i16; 4], n) } };
                let timeout = frame[2] as i64;
                let deadline = (timeout >= 0).then(|| crate::arch::timer::deadline_after_ms(timeout as u64));
                Ok(poll_fds(fds, deadline).unwrap_or(u64::MAX - 1))
            }
        }
        fds::TRUNCATE => get(frame[0]).and_then(|f| f.truncate(frame[1] as usize).map(|()| 0)),
        fds::SHUTDOWN => get(frame[0]).and_then(|f| {
            if matches!(&*f, crate::fd::Object::Unix { .. }) {
                return Ok(0);
            }
            if frame[1] != 0 {
                if let crate::fd::Socket::Conn(c) = &*socket_of(&f)?.lock() {
                    crate::net::conn_close(c);
                }
            }
            Ok(0)
        }),
        _ => Err(format!("unknown file descriptor call {}", syscall_num)),
    };
    frame[0] = result.unwrap_or_else(|e| fail(&e));
}

// ---- windows -------------------------------------------------------------------

mod ui {
    use kos_derive::const_unique;

    pub const UI_CREATE_WINDOW: u64 = 0;
    pub const UI_CLOSE_WINDOW: u64 = 1;
    pub const UI_TEST_WINDOW: u64 = 2;
    pub const UI_POLL_EVENT: u64 = 3;  // poll(id) -> 0 none, n+1 button n clicked, u64::MAX closed
    // Canvases: windows a program draws pixels into (ui/apps/canvas.rs).
    pub const UI_CANVAS_OPEN: u64 = 4;     // (title, width, height) -> id, or u64::MAX
    pub const UI_CANVAS_PRESENT: u64 = 5;  // (id, pixels, count) -> 0, or u64::MAX
    pub const UI_CANVAS_POLL: u64 = 6;     // (id, *event) -> 1 event, 0 none, u64::MAX no such canvas
    pub const UI_CANVAS_CLOSE: u64 = 7;    // (id)
    // The desktop's clipboard (ui/window.rs), shared with every window.
    pub const UI_CLIPBOARD_SET: u64 = 8;   // (text, len) -> 0; UTF-8, up to 1 MiB
    pub const UI_CLIPBOARD_GET: u64 = 9;   // (buf, max) -> the clipboard's length
    // A notification on the desktop (ui/notify.rs), from the calling program.
    pub const UI_NOTIFY: u64 = 10;         // (title, len, body, len, flags: 1 urgent) -> its id

    const_unique!(UI_CREATE_WINDOW, UI_CLOSE_WINDOW, UI_TEST_WINDOW, UI_POLL_EVENT,
        UI_CANVAS_OPEN, UI_CANVAS_PRESENT, UI_CANVAS_POLL, UI_CANVAS_CLOSE, UI_CLIPBOARD_SET, UI_CLIPBOARD_GET,
        UI_NOTIFY);
}

// typedef struct {
//     size_t x, y, w, h;
//     const char* text;
// } ui_element_desc_t;
#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct RawElementDesc {
    pub x: usize,
    pub y: usize,
    pub w: usize,
    pub h: usize,
    pub text: u64,
}

impl RawElementDesc {
    /// A label if `h` is 0 (with `w` packing its color and scale), else a
    /// button. None if its text isn't a valid string.
    fn read(&self, frame: &SyscallContext) -> Option<WindowElementDesc> {
        let text = user_cstr(frame, self.text)?.to_string();
        Some(if self.h == 0 {
            WindowElementDesc::Label { x: self.x, y: self.y, text, color: crate::ui::color::rgb_to_xrgb8888((self.w >> 0) as u8, (self.w >> 8) as u8, (self.w >> 16) as u8), scale: self.w >> 24 }
        } else {
            WindowElementDesc::Button { x: self.x, y: self.y, w: self.w, h: self.h, label: text }
        })
    }
}

/// `canvas_event_t` in userspace/libc/canvas.h.
#[repr(C)]
struct RawCanvasEvent {
    kind: i32,
    x: i32,
    y: i32,
    /// The button pressed or released, or every button held during a move.
    buttons: i32,
    key: i32,
}

impl From<crate::ui::apps::canvas::CanvasEvent> for RawCanvasEvent {
    fn from(e: crate::ui::apps::canvas::CanvasEvent) -> Self {
        use crate::ui::apps::canvas::CanvasEvent::*;
        let (kind, x, y, buttons, key) = match e {
            MouseDown { x, y, button } => (1, x, y, button as i32, 0),
            MouseUp { x, y, button } => (2, x, y, button as i32, 0),
            MouseMove { x, y, buttons } => (3, x, y, buttons as i32, 0),
            Key(code) => (4, 0, 0, 0, code as i32),
            Closed => (5, 0, 0, 0, 0),
            Scroll(clicks) => (6, 0, 0, 0, clicks),
        };
        RawCanvasEvent { kind, x, y, buttons, key }
    }
}

/// Window syscalls. A program can only use windows it opened itself, and
/// they're closed for it when it ends.
#[syscall(6)]
pub fn syscall_ui(frame: &mut SyscallContext) {
    use crate::process::{self, WindowKind};
    let syscall_num = frame.regs[16];
    match syscall_num {
        ui::UI_CREATE_WINDOW => {
            let count = frame[2] as usize;
            let size = count.checked_mul(size_of::<RawElementDesc>());
            let elements = user_cstr(frame, frame[0]).zip(size.filter(|&n| user_ok(frame, frame[1], n, 8))).and_then(|(title, _)| {
                let raw = unsafe { core::slice::from_raw_parts(frame[1] as *const RawElementDesc, count) };
                Some((title, raw.iter().map(|e| e.read(frame)).collect::<Option<Vec<_>>>()?))
            });
            frame[0] = match elements {
                Some((title, elements)) => {
                    let id = crate::ui::window::open_window(title, elements);
                    process::add_window(id, WindowKind::Widgets);
                    id as u64
                }
                None => u64::MAX,
            };
        }
        ui::UI_CLOSE_WINDOW => {
            let id = frame[0] as WindowId;
            if process::owns_window(id, WindowKind::Widgets) {
                process::remove_window(id);
                crate::ui::window::close_window(id);
            }
        }
        ui::UI_TEST_WINDOW => {
            use alloc::vec;
            use alloc::string::String;
            let elements = vec![
                WindowElementDesc::Label {
                    x: 10,
                    y: 10,
                    text: String::from("SYSCALL TEST WINDOW"),
                    color: crate::ui::color::rgb_to_xrgb8888(0, 0, 0),
                    scale: 3,
                },
                WindowElementDesc::Button {
                    x: 10,
                    y: 50,
                    w: 120,
                    h: 30,
                    label: String::from("BUTTON A"),
                },
                WindowElementDesc::Button {
                    x: 140,
                    y: 50,
                    w: 120,
                    h: 30,
                    label: String::from("BUTTON B"),
                },
            ];
            let id = crate::ui::window::open_window("Syscall Test", elements);
            process::add_window(id, WindowKind::Widgets);
            frame[0] = id as u64;
        }
        ui::UI_POLL_EVENT => {
            use crate::ui::window::WindowEvent;
            let id = frame[0] as WindowId;
            frame[0] = if !process::owns_window(id, WindowKind::Widgets) {
                u64::MAX
            } else {
                match crate::ui::window::poll_window_event(id) {
                    None => 0,
                    Some(WindowEvent::ElementActivated(n)) => n as u64 + 1,
                    Some(WindowEvent::Closed) => u64::MAX,
                }
            };
        }
        ui::UI_CANVAS_OPEN => {
            let title = user_cstr(frame, frame[0]).unwrap_or("Canvas");
            frame[0] = match crate::ui::apps::canvas::open(title, frame[1] as usize, frame[2] as usize) {
                Some(id) => {
                    process::add_window(id, WindowKind::Canvas);
                    id as u64
                }
                None => u64::MAX,
            };
        }
        ui::UI_CANVAS_PRESENT => {
            use crate::ui::apps::canvas;
            let id = frame[0] as WindowId;
            // The length must match the canvas, so a wrong size can't
            // read past the end of the program's frame.
            let ok = match canvas::pixel_count(id) {
                Some(n) if process::owns_window(id, WindowKind::Canvas) && frame[1] != 0 && frame[2] as usize == n
                    && user_ok(frame, frame[1], n * 4, 4) => {
                    let pixels = unsafe { core::slice::from_raw_parts(frame[1] as *const u32, n) };
                    canvas::present(id, pixels)
                }
                _ => false,
            };
            frame[0] = if ok { 0 } else { u64::MAX };
        }
        ui::UI_CANVAS_POLL => {
            let id = frame[0] as WindowId;
            let out = frame[1];
            if !process::owns_window(id, WindowKind::Canvas) || (out != 0 && !user_ok(frame, out, size_of::<RawCanvasEvent>(), 4)) {
                frame[0] = u64::MAX;
                return;
            }
            frame[0] = match crate::ui::apps::canvas::poll(id) {
                Ok(Some(event)) => {
                    if out != 0 {
                        unsafe { (out as *mut RawCanvasEvent).write(event.into()) };
                    }
                    1
                }
                Ok(None) => 0,
                Err(()) => u64::MAX,
            };
        }
        ui::UI_CANVAS_CLOSE => {
            let id = frame[0] as WindowId;
            if process::owns_window(id, WindowKind::Canvas) {
                process::remove_window(id);
                crate::ui::apps::canvas::close(id);
            }
        }
        ui::UI_CLIPBOARD_SET => {
            frame[0] = match user_bytes(frame, frame[0], frame[1]) {
                Some(bytes) if bytes.len() <= crate::ui::window::CLIPBOARD_MAX => match core::str::from_utf8(bytes) {
                    Ok(text) => {
                        crate::ui::window::set_clipboard(text);
                        0
                    }
                    Err(_) => fail("the clipboard takes UTF-8 text"),
                },
                Some(_) => fail("too much for the clipboard (1 MiB at most)"),
                None => fail("bad address"),
            };
        }
        ui::UI_CLIPBOARD_GET => {
            let text = crate::ui::window::clipboard();
            frame[0] = copy_out(frame, frame[0], frame[1], text.as_bytes());
        }
        ui::UI_NOTIFY => {
            let (Some(title), Some(body)) = (user_str(frame, frame[0], frame[1]), user_str(frame, frame[2], frame[3])) else {
                frame[0] = fail("a notification is UTF-8 text");
                return;
            };
            if title.trim().is_empty() {
                frame[0] = fail("a notification needs a title");
                return;
            }
            let mut name = [0u8; 12];
            crate::scheduler::current_task_label(&mut name);
            let len = name.iter().position(|&b| b == 0).unwrap_or(name.len());
            let from = core::str::from_utf8(&name[..len]).unwrap_or("a program");
            frame[0] = match crate::ui::notify::post(from, title, body, frame[4] & 1 != 0) {
                0 => fail("too many notifications waiting"),
                id => id,
            };
        }
        _ => { log::warn!("ui syscall: unknown sub-command {}", frame[16]); }
    }
}

// ---- time ----------------------------------------------------------------------

mod time {
    use kos_derive::const_unique;

    pub const TIME_DELAY_MS: u64 = 0;
    pub const TIME_DELAY_S: u64 = 1;
    pub const TIME_UPTIME_MS: u64 = 2;  // -> milliseconds since boot
    pub const TIME_UNIX: u64 = 3;       // -> seconds since 1970 (UTC), or u64::MAX without a clock
    pub const TIME_UTC_OFFSET: u64 = 4; // -> the local time zone's offset from UTC, in seconds
    pub const TIME_MONOTONIC_NS: u64 = 5; // -> nanoseconds since boot
    pub const TIME_REAL_NS: u64 = 6;      // -> nanoseconds since 1970 (UTC), or u64::MAX without a clock
    pub const TIME_SLEEP_NS: u64 = 7;     // (ns) -> 0 slept, 1 woken early by a signal

    const_unique!(TIME_DELAY_MS, TIME_DELAY_S, TIME_UPTIME_MS, TIME_UNIX, TIME_UTC_OFFSET, TIME_MONOTONIC_NS, TIME_REAL_NS, TIME_SLEEP_NS);
}

/// Timer ticks as nanoseconds.
fn ticks_to_ns(ticks: u64) -> u64 {
    (ticks as u128 * 1_000_000_000 / crate::arch::timer::frequency() as u128) as u64
}

/// The real time in nanoseconds: the clock's seconds when first asked,
/// then the timer's ticks since.
fn real_time_ns() -> Option<u64> {
    use core::sync::atomic::{AtomicU64, Ordering};
    static BASE_S: AtomicU64 = AtomicU64::new(0);
    static BASE_TICKS: AtomicU64 = AtomicU64::new(0);
    if BASE_S.load(Ordering::Acquire) == 0 {
        let unix = crate::drivers::rtc::unix_time()?;
        BASE_TICKS.store(crate::arch::timer::now(), Ordering::Relaxed);
        BASE_S.store(unix, Ordering::Release);
    }
    let since = crate::arch::timer::now().saturating_sub(BASE_TICKS.load(Ordering::Relaxed));
    Some(BASE_S.load(Ordering::Acquire) * 1_000_000_000 + ticks_to_ns(since))
}

#[syscall(7)]
pub fn syscall_time(frame: &mut SyscallContext) {
    let syscall_number = frame[16];
    match syscall_number {
        time::TIME_DELAY_MS => {
            let ms = frame[0];
            crate::arch::timer::delay_ms(ms);
        }
        time::TIME_DELAY_S => {
            let s = frame[0];
            crate::arch::timer::delay_ms(s.saturating_mul(1000));
        }
        time::TIME_UPTIME_MS => frame[0] = crate::arch::timer::uptime_ms(),
        time::TIME_UNIX => frame[0] = crate::drivers::rtc::unix_time().unwrap_or(u64::MAX),
        time::TIME_UTC_OFFSET => frame[0] = crate::drivers::rtc::utc_offset() as i64 as u64,
        time::TIME_MONOTONIC_NS => frame[0] = ticks_to_ns(crate::arch::timer::now()),
        time::TIME_REAL_NS => frame[0] = real_time_ns().unwrap_or(u64::MAX),
        time::TIME_SLEEP_NS => {
            let ticks = (frame[0] as u128 * crate::arch::timer::frequency() as u128 / 1_000_000_000).min(u64::MAX as u128 / 2) as u64;
            let deadline = crate::arch::timer::now().saturating_add(ticks);
            let woken = crate::process::SIGNALLED.wait_until_deadline(Some(deadline), || {
                crate::process::signal_pending() || scheduler::current_killed()
            });
            frame[0] = woken as u64;
        }
        _ => { log::warn!("time syscall: unknown sub-command {}", frame[16]); }
    }
}

/// `args(buf, max_len)`: copies up to `max_len` bytes of the program's
/// command-line arguments (everything after its name) into `buf`, and
/// returns their full length.
#[syscall(10)]
pub fn syscall_args(frame: &mut SyscallContext) {
    // Sub-command 0: what followed the name on the command line, as text;
    // 1: argv, NUL-ended strings with argv[0] first; 2: the environment,
    // NUL-ended "NAME=value" strings. Each copies up to max bytes into buf
    // and returns the full length.
    let block = match frame[16] {
        0 => crate::process::args().unwrap_or_default().into_bytes(),
        1 => crate::process::argv().unwrap_or_default(),
        2 => crate::process::env().unwrap_or_default(),
        _ => { frame[0] = u64::MAX; return }
    };
    let Some(buf) = user_bytes_mut(frame, frame[0], frame[1]) else { frame[0] = u64::MAX; return };
    let n = block.len().min(buf.len());
    buf[..n].copy_from_slice(&block[..n]);
    frame[0] = block.len() as u64;
}

// ---- random numbers ------------------------------------------------------------

/// `random(buf, len)`: fills `buf` with random bytes (rand::fill). Returns
/// 0, or u64::MAX if this CPU has no random number generator to seed it.
#[syscall(11)]
pub fn syscall_random(frame: &mut SyscallContext) {
    if !crate::rand::available() {
        frame[0] = fail("this CPU has no random number generator");
        return;
    }
    let Some(buf) = user_bytes_mut(frame, frame[0], frame[1]) else { frame[0] = fail("bad buffer"); return };
    crate::rand::fill(buf);
    frame[0] = 0;
}

// ---- crypto --------------------------------------------------------------------

mod crypto {
    use kos_derive::const_unique;

    pub const SHA256: u64 = 0;      // (data, len, out[32])
    pub const SHA512: u64 = 1;      // (data, len, out[64])
    pub const HMAC_SHA256: u64 = 2; // (key, key_len, data, data_len, out[32])
    pub const AES_GCM_SEAL: u64 = 3; // (aead*): encrypts in place, writes the tag
    pub const AES_GCM_OPEN: u64 = 4; // (aead*): checks the tag, decrypts in place
    pub const ARGON2ID_HASH: u64 = 5;   // (password, len, out, max) -> the PHC string's length
    pub const ARGON2ID_VERIFY: u64 = 6; // (password, len, phc) -> 1 if it matches, else 0

    const_unique!(SHA256, SHA512, HMAC_SHA256, AES_GCM_SEAL, AES_GCM_OPEN, ARGON2ID_HASH, ARGON2ID_VERIFY);
}

/// What a program passes for AES-256-GCM (libc's `aead_t`): pointers to
/// the 32-byte key and 12-byte nonce, the additional data and its length,
/// the data and its length, and a pointer to the 16-byte tag.
const AEAD_SIZE: usize = 7 * 8;

/// Copies `bytes` to the program's `ptr`, which must have room for all of
/// them. Returns 0, or fails.
fn write_out(frame: &SyscallContext, ptr: u64, bytes: &[u8]) -> u64 {
    match user_bytes_mut(frame, ptr, bytes.len() as u64) {
        Some(out) => { out.copy_from_slice(bytes); 0 }
        None => fail("bad output buffer"),
    }
}

#[syscall(15)]
pub fn syscall_crypto(frame: &mut SyscallContext) {
    let syscall_num = frame[16];
    frame[0] = match syscall_num {
        crypto::SHA256 | crypto::SHA512 => {
            let Some(data) = user_bytes(frame, frame[0], frame[1]) else { frame[0] = fail("bad data"); return };
            if syscall_num == crypto::SHA256 {
                write_out(frame, frame[2], &crate::crypto::sha256(data))
            } else {
                write_out(frame, frame[2], &crate::crypto::sha512(data))
            }
        }
        crypto::HMAC_SHA256 => {
            let (Some(key), Some(data)) = (user_bytes(frame, frame[0], frame[1]), user_bytes(frame, frame[2], frame[3]))
            else { frame[0] = fail("bad key or data"); return };
            write_out(frame, frame[4], &crate::crypto::hmac_sha256(key, data))
        }
        crypto::AES_GCM_SEAL | crypto::AES_GCM_OPEN => {
            let Some(raw) = user_ok(frame, frame[0], AEAD_SIZE, 8).then(|| unsafe {
                core::slice::from_raw_parts(frame[0] as *const u64, 7)
            }) else { frame[0] = fail("bad aead_t"); return };
            let (key, nonce, aad, aad_len, data, len, tag) = (raw[0], raw[1], raw[2], raw[3], raw[4], raw[5], raw[6]);
            let (Some(key), Some(nonce), Some(aad), Some(data), Some(tag)) = (
                user_bytes(frame, key, 32), user_bytes(frame, nonce, 12), user_bytes(frame, aad, aad_len),
                user_bytes_mut(frame, data, len), user_bytes_mut(frame, tag, 16),
            ) else { frame[0] = fail("bad key, nonce, data or tag"); return };
            let (key, nonce) = (key.try_into().unwrap(), nonce.try_into().unwrap());
            if syscall_num == crypto::AES_GCM_SEAL {
                tag.copy_from_slice(&crate::crypto::aes256gcm_seal(key, nonce, aad, data));
                0
            } else if crate::crypto::aes256gcm_open(key, nonce, aad, data, (&*tag).try_into().unwrap()) {
                0
            } else {
                fail("the data or its tag has been changed")
            }
        }
        crypto::ARGON2ID_HASH => {
            let Some(password) = user_bytes(frame, frame[0], frame[1]) else { frame[0] = fail("bad password"); return };
            let phc = match crate::crypto::argon::hash(password) {
                Ok(phc) => phc,
                Err(e) => { frame[0] = fail(e); return }
            };
            // With a NUL after it, if there's room.
            let mut out = phc.into_bytes();
            out.push(0);
            match copy_out(frame, frame[2], frame[3], &out) {
                u64::MAX => fail("bad output buffer"),
                n if n > frame[3] => fail("the output buffer is too small"),
                n => n - 1,
            }
        }
        crypto::ARGON2ID_VERIFY => {
            let (Some(password), Some(phc)) = (user_bytes(frame, frame[0], frame[1]), user_cstr(frame, frame[2]))
            else { frame[0] = fail("bad password or hash"); return };
            crate::crypto::argon::verify(password, phc) as u64
        }
        _ => { log::warn!("crypto syscall: unknown sub-command {}", syscall_num); u64::MAX }
    };
}

// ---- network -------------------------------------------------------------------

mod net {
    use kos_derive::const_unique;

    pub const HTTP: u64 = 0;         // (request*) -> status code; keeps the response
    pub const HTTP_BODY: u64 = 1;    // (buf, max) -> the last response's body length
    pub const HTTP_HEADERS: u64 = 2; // (buf, max) -> its "Name: value\n" headers' length
    pub const PING: u64 = 3;         // (host) -> round trip in ms
    pub const ADDRESS: u64 = 4;      // (buf, max) -> this machine's IPv4 address, as text
    pub const TCP_CONNECT: u64 = 5;  // (host, port) -> connection id
    pub const TCP_SEND: u64 = 6;     // (id, data, len) -> bytes sent
    pub const TCP_RECV: u64 = 7;     // (id, buf, max, dont_wait) -> bytes read; 0 = closed; u64::MAX - 1 = nothing yet
    pub const TCP_CLOSE: u64 = 8;    // (id)
    pub const UDP_OPEN: u64 = 9;     // (port) -> socket id
    pub const UDP_SEND: u64 = 10;    // (id, to*, data, len) -> 0
    pub const UDP_RECV: u64 = 11;    // (id, buf, max, from*, dont_wait) -> bytes read; u64::MAX - 1 = nothing yet
    pub const UDP_CLOSE: u64 = 12;   // (id)
    pub const TCP_LISTEN: u64 = 13;  // (port) -> listener id
    pub const TCP_ACCEPT: u64 = 14;  // (id, from*, dont_wait) -> connection id; u64::MAX - 1 = nothing yet
    pub const TCP_LISTEN_CLOSE: u64 = 15; // (id)
    pub const RESOLVE: u64 = 16;     // (host) -> its IPv4 address as a number (a << 24 | ... | d)

    const_unique!(HTTP, HTTP_BODY, HTTP_HEADERS, PING, ADDRESS, TCP_CONNECT, TCP_SEND, TCP_RECV, TCP_CLOSE,
        UDP_OPEN, UDP_SEND, UDP_RECV, UDP_CLOSE, TCP_LISTEN, TCP_ACCEPT, TCP_LISTEN_CLOSE, RESOLVE);
}

/// What a program passes for an HTTP request (libc's `http_request_t`):
/// method, URL and headers are NUL-terminated (method and headers may be
/// null), then the body and its length.
const HTTP_REQUEST_SIZE: usize = 5 * 8;

/// Where a datagram goes or came from (libc's `udp_addr_t`): a pointer to
/// a NUL-terminated host going out, and the IPv4 address (as a big-endian
/// number) coming in; then the port. An accepted connection's peer comes
/// in the same way.
const UDP_ADDR_SIZE: usize = 2 * 8;

/// Writes `addr` where a program asked for it (see UDP_ADDR_SIZE); `to`
/// was checked already, and may be null.
fn write_peer(to: *mut u64, addr: Option<core::net::SocketAddr>) {
    if let (false, Some(core::net::SocketAddr::V4(a))) = (to.is_null(), addr) {
        unsafe {
            to.write(u32::from(*a.ip()) as u64);
            to.add(1).write(a.port() as u64);
        }
    }
}

#[syscall(12)]
pub fn syscall_net(frame: &mut SyscallContext) {
    let syscall_num = frame[16];
    frame[0] = match syscall_num {
        net::HTTP => {
            let Some(raw) = user_ok(frame, frame[0], HTTP_REQUEST_SIZE, 8).then(|| unsafe {
                core::slice::from_raw_parts(frame[0] as *const u64, 5)
            }) else { frame[0] = fail("bad request"); return };
            let (method, url, headers, body, body_len) = (raw[0], raw[1], raw[2], raw[3], raw[4]);
            let method = if method == 0 { Some("GET") } else { user_cstr(frame, method) };
            let headers = if headers == 0 { Some("") } else { user_cstr(frame, headers) };
            let (Some(method), Some(url), Some(headers), Some(body)) =
                (method, user_cstr(frame, url), headers, user_bytes(frame, body, body_len))
            else { frame[0] = fail("bad request"); return };
            let opts = crate::net::RequestOptions {
                method: method.to_ascii_uppercase(),
                headers: headers.to_string(),
                body: body.to_vec(),
            };
            crate::process::set_http(None);
            match crate::net::fetch_with(url, opts).wait_unless_killed() {
                Some(Ok(resp)) => {
                    let mut text = alloc::string::String::new();
                    for (name, value) in &resp.headers {
                        text.push_str(&format!("{}: {}\n", name, value));
                    }
                    let status = resp.status as u64;
                    crate::process::set_http(Some(crate::process::HttpReply { body: resp.body, headers: text }));
                    status
                }
                Some(Err(e)) => fail(&e),
                None => u64::MAX,
            }
        }
        net::HTTP_BODY | net::HTTP_HEADERS => {
            // Check the buffer first: that takes the process table's lock,
            // which `with_http` holds.
            let Some(buf) = user_bytes_mut(frame, frame[0], frame[1]) else { frame[0] = fail("bad buffer"); return };
            crate::process::with_http(|reply| {
                let data = match reply {
                    Some(r) if syscall_num == net::HTTP_BODY => &r.body[..],
                    Some(r) => r.headers.as_bytes(),
                    None => return u64::MAX,
                };
                let n = data.len().min(buf.len());
                buf[..n].copy_from_slice(&data[..n]);
                data.len() as u64
            }).unwrap_or(u64::MAX)
        }
        net::PING => {
            let Some(host) = user_cstr(frame, frame[0]) else { frame[0] = fail("bad host name"); return };
            match crate::net::ping(host).wait_unless_killed() {
                Some(Ok(ms)) => ms,
                Some(Err(e)) => fail(&e),
                None => u64::MAX,
            }
        }
        net::ADDRESS => match crate::net::status().address {
            Some(cidr) => copy_out(frame, frame[0], frame[1], format!("{}", cidr.address()).as_bytes()),
            None => fail("no network address yet"),
        },
        net::TCP_CONNECT => {
            let Some(host) = user_cstr(frame, frame[0]) else { frame[0] = fail("bad host name"); return };
            let Ok(port) = u16::try_from(frame[1]) else { frame[0] = fail("bad port"); return };
            crate::net::tcp_connect(host, port).unwrap_or_else(|e| fail(&e))
        }
        net::TCP_SEND => {
            let Some(data) = user_bytes(frame, frame[1], frame[2]) else { frame[0] = fail("bad buffer"); return };
            match crate::net::tcp_send(frame[0], data) {
                Ok(n) => n as u64,
                Err(e) => fail(&e),
            }
        }
        net::TCP_RECV => {
            let (id, dont_wait) = (frame[0], frame[3] != 0);
            let Some(buf) = user_bytes_mut(frame, frame[1], frame[2]) else { frame[0] = fail("bad buffer"); return };
            match crate::net::tcp_recv(id, buf, !dont_wait) {
                Ok(Some(n)) => n as u64,
                Ok(None) => u64::MAX - 1,
                Err(e) => fail(&e),
            }
        }
        net::TCP_CLOSE => {
            crate::net::tcp_close(frame[0]);
            0
        }
        net::UDP_OPEN => {
            let Ok(port) = u16::try_from(frame[0]) else { frame[0] = fail("bad port"); return };
            crate::net::udp_open(port).unwrap_or_else(|e| fail(&e))
        }
        net::UDP_SEND => {
            let Some(to) = user_ok(frame, frame[1], UDP_ADDR_SIZE, 8).then(|| unsafe {
                core::slice::from_raw_parts(frame[1] as *const u64, 2)
            }) else { frame[0] = fail("bad address"); return };
            let (Some(host), Ok(port)) = (user_cstr(frame, to[0]), u16::try_from(to[1]))
            else { frame[0] = fail("bad address"); return };
            let Some(data) = user_bytes(frame, frame[2], frame[3]) else { frame[0] = fail("bad buffer"); return };
            match crate::net::udp_send(frame[0], host, port, data) {
                Ok(()) => 0,
                Err(e) => fail(&e),
            }
        }
        net::UDP_RECV => {
            let (id, from, dont_wait) = (frame[0], frame[3], frame[4] != 0);
            let Some(buf) = user_bytes_mut(frame, frame[1], frame[2]) else { frame[0] = fail("bad buffer"); return };
            let Some(from) = (from == 0 || user_ok(frame, from, UDP_ADDR_SIZE, 8)).then_some(from as *mut u64)
            else { frame[0] = fail("bad address"); return };
            match crate::net::udp_recv(id, !dont_wait) {
                Ok(Some(d)) => {
                    write_peer(from, Some(d.from));
                    // A datagram longer than the buffer is cut short.
                    let n = d.data.len().min(buf.len());
                    buf[..n].copy_from_slice(&d.data[..n]);
                    n as u64
                }
                Ok(None) => u64::MAX - 1,
                Err(e) => fail(&e),
            }
        }
        net::UDP_CLOSE => {
            crate::net::udp_close(frame[0]);
            0
        }
        net::TCP_LISTEN => {
            let Ok(port) = u16::try_from(frame[0]) else { frame[0] = fail("bad port"); return };
            crate::net::tcp_listen(port).unwrap_or_else(|e| fail(&e))
        }
        net::TCP_ACCEPT => {
            let (id, from, dont_wait) = (frame[0], frame[1], frame[2] != 0);
            let Some(from) = (from == 0 || user_ok(frame, from, UDP_ADDR_SIZE, 8)).then_some(from as *mut u64)
            else { frame[0] = fail("bad address"); return };
            match crate::net::tcp_accept(id, !dont_wait) {
                Ok(Some((conn, peer))) => {
                    write_peer(from, peer);
                    conn
                }
                Ok(None) => u64::MAX - 1,
                Err(e) => fail(&e),
            }
        }
        net::TCP_LISTEN_CLOSE => {
            crate::net::tcp_listen_close(frame[0]);
            0
        }
        net::RESOLVE => {
            let Some(host) = user_cstr(frame, frame[0]) else { frame[0] = fail("bad host name"); return };
            match crate::net::resolve(host).wait_unless_killed() {
                Some(Ok(ip)) => u32::from_be_bytes(ip.octets()) as u64,
                Some(Err(e)) => fail(&e),
                None => u64::MAX,
            }
        }
        _ => { log::warn!("net syscall: unknown sub-command {}", syscall_num); u64::MAX }
    };
}

// ---- processes -----------------------------------------------------------------

mod proc {
    use kos_derive::const_unique;

    pub const SPAWN: u64 = 0;      // (path, args) -> task id; it gets the caller's stdin, stdout and stderr
    pub const WAIT: u64 = 1;       // (id) -> its exit status, once it has ended
    pub const KILL: u64 = 2;       // (id) -> 0
    pub const SELF_ID: u64 = 3;    // -> the caller's task id
    pub const RUNNING: u64 = 4;    // (id) -> 1 if it's a program still running, else 0
    pub const LAST_ERROR: u64 = 5; // (buf, max) -> why the last call failed, as text
    pub const SPAWN_IO: u64 = 6;   // (path, args, int fds[3]) -> task id; its stdin, stdout and stderr are the caller's fds[0..3] (-1: the same one)
    pub const TASKS: u64 = 7;      // (buf, max) -> length of a line per task: "id core state cpu% kind name", tab-separated, then "core N idle%" lines
    pub const UID: u64 = 8;        // -> the uid the caller acts as
    pub const USER_NAME: u64 = 9;  // (uid, buf, max) -> the length of that account's name (or the number)
    pub const USER_ID: u64 = 10;   // (name) -> that account's uid
    pub const USER_LOGIN: u64 = 11; // (name, password, len) -> that account's uid, if the password is right (slowly)
    pub const SET_UID: u64 = 12;    // (uid) -> 0; act as uid from now on (only programs root started)
    pub const SPAWN_V: u64 = 13;    // (path, struct kos_spawn*, flags) -> task id; SPAWN_IO with argv and the environment given (see SpawnV)
    pub const PARENT: u64 = 14;     // -> the id of the program that started the caller, or 0
    pub const SIGNAL: u64 = 15;     // (id, sig) -> 0; sends a signal (0: only checks it's there)
    pub const SIG_SETUP: u64 = 16;  // (dispatcher, handled mask, ignored mask, on-alternate-stack mask, process::SIG_ABI_UCONTEXT) -> 0
    pub const SIG_MASK: u64 = 17;   // (how, set) -> the blocked mask before; how: 0 block, 1 unblock, 2 set, 3 ask
    pub const SIG_RETURN: u64 = 18; // (context) -> back to where the handler interrupted
    pub const SIG_PENDING: u64 = 19; // -> the pending mask
    pub const SIG_SUSPEND: u64 = 20; // (mask) -> waits for a signal with only mask blocked
    pub const THREAD_CREATE: u64 = 21; // (entry, sp, arg, tp, clear_tid*) -> the new thread's id
    pub const THREAD_EXIT: u64 = 22;   // () -> ends the calling thread (the program, if it's the last)
    pub const FUTEX_WAIT: u64 = 23;    // (u32*, expected, timeout ns or u64::MAX) -> 0 woken; u64::MAX - 1 timed out; u64::MAX - 2 a signal came
    pub const FUTEX_WAKE: u64 = 24;    // (u32*, n) -> how many waiters it woke
    pub const THREAD_SELF: u64 = 25;   // -> the calling thread's id
    pub const TLS_INFO: u64 = 26;      // (u64 out[4]) -> 0; the TLS image: its address, .tdata size, whole size, alignment
    pub const THREAD_SIGNAL: u64 = 27; // (thread id, sig) -> 0; to one thread of the calling program
    pub const SIG_WAIT: u64 = 28;      // (set) -> the signal taken; sigwait. Fails "interrupted"
    pub const PROGRAM_CORES: u64 = 29; // -> how many cores run programs (sysconf's processor count)
    pub const FORK: u64 = 30;       // -> the child's id in the caller, 0 in the child (see process::fork)
    pub const EXEC: u64 = 31;       // (path, struct kos_spawn*) -> only returns if it fails; the caller becomes that program (its fds are ignored)
    pub const TIMER_SET: u64 = 32;  // (id, sig, value ns, interval ns, u64 old[2] or 0) -> 0; arms (value 0: disarms) timer id (0: ITIMER_REAL); old = (ns left, interval)
    pub const TIMER_GET: u64 = 33;  // (id, u64 out[2]) -> 0; (ns left, interval ns), (0, 0) if not armed
    pub const SET_PGID: u64 = 34;   // (id or 0, pgid or 0) -> 0; setpgid
    pub const GET_PGID: u64 = 35;   // (id or 0) -> its process group
    pub const SET_SID: u64 = 36;    // -> the new session's id; setsid
    pub const GET_SID: u64 = 37;    // (id or 0) -> its session
    pub const SIGNAL_GROUP: u64 = 38; // (pgid or 0, sig) -> 0; sends a signal to every program in a process group (0: the caller's)
    pub const DL_INFO: u64 = 39;    // (u64 out[5]) -> 0; for the dynamic linker: the program's base, program headers, their count, entry point, and the linker's own base (all 0 if static)
    pub const TLS_SET: u64 = 40;    // (u64 in[5]) -> 0; replaces the TLS image new threads copy: address, .tdata size, whole size, alignment, offset from the thread pointer
    pub const TLS_LAYOUT: u64 = 41; // (u64 out[5]) -> 0; the TLS image as TLS_SET takes it
    pub const SIGALTSTACK: u64 = 43; // (const stack_t* new or 0, stack_t* old or 0) -> 0; the calling thread's alternate signal stack
    pub const EXE_PATH: u64 = 42;   // (buf, max) -> the length of the absolute path of the file the caller was loaded from
    pub const HWCAP: u64 = 44;      // (which: 0 or 1) -> Linux's AT_HWCAP or AT_HWCAP2 bits for this CPU (arch::hwcap)

    const_unique!(SPAWN, WAIT, KILL, SELF_ID, RUNNING, LAST_ERROR, SPAWN_IO, TASKS, UID, USER_NAME, USER_ID, USER_LOGIN, SET_UID, SPAWN_V, PARENT,
        SIGNAL, SIG_SETUP, SIG_MASK, SIG_RETURN, SIG_PENDING, SIG_SUSPEND, THREAD_CREATE, THREAD_EXIT, FUTEX_WAIT, FUTEX_WAKE,
        THREAD_SELF, TLS_INFO, THREAD_SIGNAL, SIG_WAIT, PROGRAM_CORES, FORK, EXEC, TIMER_SET, TIMER_GET,
        SET_PGID, GET_PGID, SET_SID, GET_SID, SIGNAL_GROUP, DL_INFO, TLS_SET, TLS_LAYOUT, EXE_PATH, SIGALTSTACK, HWCAP);

    /// What SPAWN_V's second argument points at (libc's struct kos_spawn).
    #[repr(C)]
    #[derive(Clone, Copy)]
    pub struct SpawnV {
        /// argv: NUL-ended strings, argv[0] first, argv_len bytes in all.
        pub argv: u64,
        pub argv_len: u64,
        /// The environment, the same way; 0 for the caller's.
        pub env: u64,
        pub env_len: u64,
        /// As SPAWN_IO's.
        pub fds: [i32; 3],
    }

    /// SPAWN_V's flags: the caller is exec'ing it. It only waits for the
    /// program and exits with its status, so the program takes its place
    /// on the console (a program started with `run` hands it the keyboard).
    pub const SPAWN_EXEC: u64 = 1;
}

#[syscall(13)]
pub fn syscall_process(frame: &mut SyscallContext) {
    let syscall_num = frame[16];
    frame[0] = match syscall_num {
        proc::SPAWN | proc::SPAWN_IO | proc::SPAWN_V => {
            let mut given = None;
            let mut blocks: Option<(alloc::vec::Vec<u8>, Option<alloc::vec::Vec<u8>>)> = None;
            let args = if syscall_num == proc::SPAWN_V {
                if !user_ok(frame, frame[1], core::mem::size_of::<proc::SpawnV>(), 8) {
                    frame[0] = fail("bad spawn arguments");
                    return;
                }
                let v = unsafe { (frame[1] as *const proc::SpawnV).read() };
                let argv = user_bytes(frame, v.argv, v.argv_len).map(alloc::vec::Vec::from);
                let env = if v.env == 0 { Some(None) } else { user_bytes(frame, v.env, v.env_len).map(|e| Some(alloc::vec::Vec::from(e))) };
                let (Some(argv), Some(env)) = (argv, env) else { frame[0] = fail("bad argv or environment"); return };
                blocks = Some((argv, env));
                given = Some(v.fds);
                Some("")
            } else if frame[1] == 0 {
                Some("")
            } else {
                user_cstr(frame, frame[1])
            };
            let (Some(path), Some(args)) = (user_cstr(frame, frame[0]), args) else { frame[0] = fail("bad path"); return };
            // Which of the caller's descriptors become the program's 0-2.
            let mut from = [0i32, 1, 2];
            if syscall_num == proc::SPAWN_IO {
                if !user_ok(frame, frame[2], 12, 4) {
                    frame[0] = fail("bad fds");
                    return;
                }
                given = Some(unsafe { (frame[2] as *const [i32; 3]).read() });
            }
            if let Some(given) = given {
                for i in 0..3 {
                    if given[i] >= 0 {
                        from[i] = given[i];
                    }
                }
            }
            let stdio = if frame.is_user() {
                let fds = from.map(|n| crate::process::fd_get(n as u64));
                if syscall_num != proc::SPAWN && fds.iter().any(Option::is_none) {
                    frame[0] = fail("bad file descriptor");
                    return;
                }
                Some(fds.map(|f| f.unwrap_or_else(crate::fd::null)))
            } else {
                None
            };
            // A program it starts never takes the keyboard from it, unless
            // it's exec'ing that program (and waits, not reading the console).
            let exec = syscall_num == proc::SPAWN_V && frame[2] & proc::SPAWN_EXEC != 0;
            let console = match crate::process::console() {
                Some(Console::Detached) => Console::Detached,
                Some(Console::Foreground) if exec => Console::Foreground,
                _ => Console::Output,
            };
            let spawned = match blocks {
                Some((argv, env)) => crate::loader::spawn_v(path, &argv, env.as_deref(), console, stdio),
                None => crate::loader::spawn(path, args, console, stdio),
            };
            match spawned {
                Ok(id) => id as u64,
                Err(e) => fail(&format!("{}: {}", path, e)),
            }
        }
        proc::WAIT => {
            let id = frame[0] as scheduler::TaskId;
            if id == scheduler::current_pid() {
                frame[0] = fail("a program can't wait for itself");
                return;
            }
            // With frame[1] set, a signal stops the wait (u64::MAX - 1).
            let interruptible = frame[1] != 0;
            crate::process::EXITED.wait_until(|| {
                crate::process::exit_status(id).is_some() || scheduler::current_killed() || (interruptible && crate::process::signal_pending())
            });
            match crate::process::exit_status(id) {
                Some(Some(status)) => status as u64,
                Some(None) => fail("no such program"),
                None if interruptible && crate::process::signal_pending() => u64::MAX - 1,
                None => u64::MAX,
            }
        }
        proc::KILL => match crate::process::kill(frame[0] as scheduler::TaskId) {
            Ok(()) => 0,
            Err(e) => fail(e),
        },
        proc::SELF_ID => match scheduler::current_pid() {
            0 => scheduler::current_id(),
            pid => pid,
        },
        proc::PARENT => crate::process::parent().unwrap_or(0) as u64,
        proc::SIGNAL => match crate::process::signal_as_caller(frame[0] as scheduler::TaskId, frame[1] as u32) {
            Ok(()) => 0,
            Err(e) => fail(e),
        },
        proc::SET_PGID => match crate::process::set_pgid(frame[0] as scheduler::TaskId, frame[1] as scheduler::TaskId) {
            Ok(()) => 0,
            Err(e) => fail(e),
        },
        proc::GET_PGID | proc::GET_SID => {
            let id = if frame[0] == 0 { scheduler::current_pid() } else { frame[0] as scheduler::TaskId };
            match crate::process::ids(id) {
                Some((_, pgid, sid)) => if syscall_num == proc::GET_PGID { pgid } else { sid },
                None => fail("no such program"),
            }
        }
        proc::SET_SID => crate::process::set_sid().unwrap_or_else(|e| fail(e)),
        proc::SIGNAL_GROUP => {
            let pgid = match frame[0] {
                0 => crate::process::my_ids().map_or(0, |(_, pgid, _)| pgid),
                g => g as scheduler::TaskId,
            };
            match crate::process::signal_group(pgid, frame[1] as u32, true) {
                Ok(()) => 0,
                Err(e) => fail(e),
            }
        }
        proc::SIG_SETUP => {
            crate::process::signal_setup(frame[0] as usize, frame[1] as u32, frame[2] as u32, frame[3] as u32, frame[4]);
            0
        }
        proc::SIG_MASK => crate::process::signal_mask(frame[0], frame[1] as u32).map(|m| m as u64).unwrap_or_else(fail),
        proc::SIG_RETURN => {
            if !frame.is_user() || !user_ok(frame, frame[0], crate::process::SIG_CONTEXT_SIZE, 16) {
                frame[0] = fail("bad signal context");
                return;
            }
            // Every register comes back, x0 included.
            let ctx = frame[0] as usize;
            crate::process::signal_return(frame, ctx);
            return;
        }
        proc::SIG_PENDING => crate::process::signals_pending() as u64,
        proc::THREAD_CREATE => {
            if !frame.is_user() {
                frame[0] = fail("only programs have threads");
                return;
            }
            let (entry, sp, arg, tp, clear_tid) = (frame[0] as usize, frame[1] as usize, frame[2], frame[3], frame[4] as usize);
            if sp % 16 != 0 || (clear_tid != 0 && !user_ok(frame, clear_tid as u64, 4, 4)) {
                frame[0] = fail("bad stack or clear_tid");
                return;
            }
            crate::process::thread_create(entry, sp, arg, tp, clear_tid).map(|t| t as u64).unwrap_or_else(fail)
        }
        proc::THREAD_EXIT => {
            crate::process::thread_exiting();
            if crate::process::only_thread() {
                drop(crate::process::fd_take_all());
            }
            frame.request = Request::Exit as u64;
            0
        }
        proc::FUTEX_WAIT => {
            if !user_ok(frame, frame[0], 4, 4) {
                frame[0] = fail("bad futex address");
                return;
            }
            let deadline = (frame[2] != u64::MAX).then(|| {
                let ticks = (frame[2] as u128 * crate::arch::timer::frequency() as u128 / 1_000_000_000).min(u64::MAX as u128 / 2) as u64;
                crate::arch::timer::now().saturating_add(ticks)
            });
            match crate::process::futex_wait(frame[0] as usize, frame[1] as u32, deadline) {
                crate::process::FutexWait::Woken => 0,
                crate::process::FutexWait::TimedOut => u64::MAX - 1,
                crate::process::FutexWait::Signalled => u64::MAX - 2,
                crate::process::FutexWait::Changed => fail("futex value changed"),
            }
        }
        proc::FUTEX_WAKE => {
            if frame[0] % 4 != 0 {
                frame[0] = fail("bad futex address");
                return;
            }
            crate::process::futex_wake(frame[0] as usize, frame[1] as u32) as u64
        }
        proc::THREAD_SELF => scheduler::current_id(),
        proc::TLS_INFO => {
            if !user_ok(frame, frame[0], 32, 8) {
                frame[0] = fail("bad buffer");
                return;
            }
            let t = crate::process::tls_image().unwrap_or_default();
            unsafe { (frame[0] as *mut [u64; 4]).write([t.addr as u64, t.filesz as u64, t.memsz as u64, t.align as u64]) };
            0
        }
        proc::TLS_LAYOUT => {
            if !user_ok(frame, frame[0], 40, 8) {
                frame[0] = fail("bad buffer");
                return;
            }
            let t = crate::process::tls_image().unwrap_or_default();
            unsafe { (frame[0] as *mut [u64; 5]).write([t.addr as u64, t.filesz as u64, t.memsz as u64, t.align.max(16) as u64, t.tp_offset() as u64]) };
            0
        }
        proc::TLS_SET => {
            if !user_ok(frame, frame[0], 40, 8) {
                frame[0] = fail("bad buffer");
                return;
            }
            let v = unsafe { (frame[0] as *const [u64; 5]).read() };
            let t = crate::loader::elf::TlsImage { addr: v[0] as usize, filesz: v[1] as usize, memsz: v[2] as usize, align: v[3] as usize, offset: v[4] as usize };
            match crate::process::set_tls_image(t) {
                Ok(()) => 0,
                Err(e) => fail(e),
            }
        }
        proc::SIGALTSTACK => {
            let size = core::mem::size_of::<crate::process::StackT>();
            let new = if frame[0] == 0 {
                None
            } else if user_ok(frame, frame[0], size, 8) {
                Some(unsafe { (frame[0] as *const crate::process::StackT).read() })
            } else {
                frame[0] = fail("bad stack_t");
                return;
            };
            if frame[1] != 0 && !user_ok(frame, frame[1], size, 8) {
                frame[0] = fail("bad stack_t");
                return;
            }
            match crate::process::sigaltstack(new, frame.sp_el0 as usize) {
                Ok(old) => {
                    if frame[1] != 0 {
                        unsafe { (frame[1] as *mut crate::process::StackT).write(old) };
                    }
                    0
                }
                Err(e) => fail(e),
            }
        }
        proc::HWCAP => {
            let (cap, cap2) = crate::arch::hwcap::hwcaps();
            if frame[0] == 0 { cap } else { cap2 }
        }
        proc::EXE_PATH => {
            let path = crate::process::exe_path().unwrap_or_default();
            let max = frame[1] as usize;
            if max > 0 {
                if !user_ok(frame, frame[0], max, 1) {
                    frame[0] = fail("bad buffer");
                    return;
                }
                let n = path.len().min(max);
                unsafe { core::ptr::copy_nonoverlapping(path.as_ptr(), frame[0] as *mut u8, n) };
            }
            path.len() as u64
        }
        proc::DL_INFO => {
            if !user_ok(frame, frame[0], 40, 8) {
                frame[0] = fail("bad buffer");
                return;
            }
            let d = crate::process::dl_info().unwrap_or_default();
            unsafe { (frame[0] as *mut [u64; 5]).write([d.base as u64, d.phdr as u64, d.phnum as u64, d.entry as u64, d.interp_base as u64]) };
            0
        }
        proc::THREAD_SIGNAL => match crate::process::signal_thread(frame[0] as scheduler::TaskId, frame[1] as u32) {
            Ok(()) => 0,
            Err(e) => fail(e),
        },
        proc::PROGRAM_CORES => scheduler::program_core_count() as u64,
        proc::EXEC => {
            if !frame.is_user() || !user_ok(frame, frame[1], core::mem::size_of::<proc::SpawnV>(), 8) {
                frame[0] = fail("bad exec arguments");
                return;
            }
            let v = unsafe { (frame[1] as *const proc::SpawnV).read() };
            let argv = user_bytes(frame, v.argv, v.argv_len).map(alloc::vec::Vec::from);
            let env = if v.env == 0 { Some(None) } else { user_bytes(frame, v.env, v.env_len).map(|e| Some(alloc::vec::Vec::from(e))) };
            let (Some(path), Some(argv), Some(env)) = (user_cstr(frame, frame[0]).map(alloc::string::String::from), argv, env) else {
                frame[0] = fail("bad path, argv or environment");
                return;
            };
            match crate::loader::exec(&path, &argv, env.as_deref(), frame) {
                // The frame now starts the new program.
                Ok(()) => return,
                Err(e) => fail(&format!("{}: {}", path, e)),
            }
        }
        proc::FORK => {
            if !frame.is_user() {
                frame[0] = fail("only programs can fork");
                return;
            }
            crate::process::fork(frame).map(|t| t as u64).unwrap_or_else(fail)
        }
        proc::TIMER_SET | proc::TIMER_GET => {
            let out = if syscall_num == proc::TIMER_GET { frame[1] } else { frame[4] };
            if !frame.is_user() || (out != 0 && !user_ok(frame, out, 16, 8)) {
                frame[0] = fail("bad timer arguments");
                return;
            }
            let pid = scheduler::current_pid();
            let r = if syscall_num == proc::TIMER_GET {
                Ok(crate::timers::get(pid, frame[0] as u32))
            } else {
                crate::timers::set(pid, frame[0] as u32, frame[1] as u32, frame[2], frame[3])
            };
            match r {
                Ok((left, interval)) => {
                    if out != 0 {
                        unsafe { (out as *mut [u64; 2]).write([left, interval]) };
                    }
                    0
                }
                Err(e) => fail(e),
            }
        }
        proc::SIG_WAIT => match crate::process::signal_wait(frame[0] as u32) {
            Some(sig) => sig as u64,
            None => fail("interrupted"),
        },
        proc::SIG_SUSPEND => {
            crate::process::signal_suspend(frame[0] as u32);
            0
        }
        proc::RUNNING => crate::process::is_running(frame[0] as scheduler::TaskId) as u64,
        proc::LAST_ERROR => {
            let why = crate::process::last_error().unwrap_or_default();
            copy_out(frame, frame[0], frame[1], why.as_bytes())
        }
        proc::TASKS => copy_out(frame, frame[0], frame[1], scheduler::tasks_text().as_bytes()),
        proc::UID => scheduler::current_uid() as u64,
        proc::USER_NAME => {
            let name = crate::users::name_of(frame[0] as crate::users::Uid);
            copy_out(frame, frame[1], frame[2], name.as_bytes())
        }
        proc::USER_ID => match user_cstr(frame, frame[0]).map(crate::users::uid_of) {
            Some(Some(uid)) => uid as u64,
            Some(None) => fail("no such user"),
            None => fail("bad name"),
        },
        proc::USER_LOGIN => {
            let (Some(name), Some(password)) = (user_cstr(frame, frame[0]), user_bytes(frame, frame[1], frame[2])) else {
                frame[0] = fail("bad name or password");
                return;
            };
            let password = alloc::string::String::from_utf8_lossy(password).into_owned();
            match crate::users::check_password(name, &password) {
                Some(account) => account.uid as u64,
                None => fail("wrong name or password"),
            }
        }
        proc::SET_UID => match crate::process::set_uid(frame[0] as crate::users::Uid) {
            Ok(()) => 0,
            Err(e) => fail(e),
        },
        _ => { log::warn!("process syscall: unknown sub-command {}", syscall_num); u64::MAX }
    };
}

#[syscall(9)]
pub fn syscall_yield(frame: &mut SyscallContext) {
    frame.request = Request::Yield as u64;
}

#[syscall(8)]
pub fn syscall_dump(_frame: &mut SyscallContext) {
    if !may_print() {
        return;
    }
    let dump = crate::arch::stacktrace::RegisterDump::capture();
    println!("{}", dump);
}

// ---- system info ---------------------------------------------------------------

/// Bytes per `utsname_t` field, NUL included (sys.h's UTS_LEN).
const UTS_LEN: usize = 65;

/// `uname(buf)`: fills `buf` (a `utsname_t`: five NUL-terminated fields of
/// UTS_LEN bytes) with the system's name, node, release, version and
/// machine. Returns 0.
#[syscall(14)]
pub fn syscall_uname(frame: &mut SyscallContext) {
    let mut fields = crate::util::SYSTEM_UNAME;
    // The nodename is the system.hostname setting.
    let hostname = crate::settings::get("system.hostname");
    fields[1] = &hostname;
    let Some(buf) = user_bytes_mut(frame, frame[0], (fields.len() * UTS_LEN) as u64) else {
        frame[0] = fail("bad buffer");
        return;
    };
    buf.fill(0);
    for (field, value) in buf.chunks_mut(UTS_LEN).zip(fields) {
        let n = value.len().min(UTS_LEN - 1);
        field[..n].copy_from_slice(&value.as_bytes()[..n]);
    }
    frame[0] = 0;
}

// ---- sound ---------------------------------------------------------------------
// One voice: each call replaces whatever was playing (see crate::sound).
// A program's sound stops when it ends, so `play` and `beep` wait for
// theirs to finish (or be replaced), like TempleOS's.

mod sound {
    use kos_derive::const_unique;

    pub const SND: u64 = 0;   // (hz) -> 0; 0 Hz is silence
    pub const BEEP: u64 = 1;  // -> 0, once it's over
    pub const PLAY: u64 = 2;  // (notes, len) -> 0, once the song is over
    pub const STOP: u64 = 3;  // -> 0
    pub const BUSY: u64 = 4;  // -> 1 if something is playing, else 0
    pub const PLAY_FILE: u64 = 5; // (path, len) -> 0, once the WAV file is over

    const_unique!(SND, BEEP, PLAY, STOP, BUSY, PLAY_FILE);
}

#[syscall(16)]
pub fn syscall_sound(frame: &mut SyscallContext) {
    // Waits for sound `id` to finish, unless the program is killed meanwhile.
    let wait = |id: u64| {
        while !crate::sound::finished(id) && !scheduler::current_killed() {
            crate::arch::timer::delay_ms(10);
        }
    };
    let result = match frame[16] {
        sound::SND => crate::sound::snd(frame[0].min(u32::MAX as u64) as u32),
        sound::BEEP => crate::sound::beep().map(wait),
        sound::PLAY => match user_str(frame, frame[0], frame[1]) {
            Some(notes) => crate::sound::play(notes).map(wait),
            None => Err("bad notes".to_string()),
        },
        sound::STOP => crate::sound::stop(),
        sound::PLAY_FILE => match user_str(frame, frame[0], frame[1]) {
            Some(path) => crate::sound::play_file(&caller_cwd(), path).map(wait),
            None => Err("bad path".to_string()),
        },
        sound::BUSY => {
            frame[0] = crate::sound::busy() as u64;
            return;
        }
        _ => {
            log::warn!("sound syscall: unknown sub-command {}", frame[16]);
            frame[0] = fail("unknown sound call");
            return;
        }
    };
    frame[0] = match result {
        Ok(()) => 0,
        Err(why) => fail(&why),
    };
}

// ---- the GPU ----------------------------------------------------------------------

mod gpu {
    use kos_derive::const_unique;

    pub const AVAILABLE: u64 = 0; // () -> 1 if there's a kos-gl device, else 0
    pub const OPEN: u64 = 1;      // (width, height) -> context
    pub const SUBMIT: u64 = 2;    // (context, commands, len, frame or 0) -> 0
    pub const HLSL: u64 = 3;      // (context | program << 32, request, len, log, log_max) -> 0, or 1 with the log
    pub const CLOSE: u64 = 4;     // (context)
    pub const GLSL: u64 = 5;      // as HLSL; program 0 only checks the shaders

    const_unique!(AVAILABLE, OPEN, SUBMIT, HLSL, CLOSE, GLSL);
}

/// GL contexts on the host's GPU, for gl.h (see drivers/virtio/kgl.rs).
/// A program can only use contexts it opened, and they're closed for it
/// when it ends. Errors return u64::MAX, with the reason kept for
/// `last_error`.
#[syscall(18)]
pub fn syscall_gpu(frame: &mut SyscallContext) {
    use crate::drivers::virtio::kgl;
    let ctx = frame[0] as u32;
    let result: Result<u64, alloc::string::String> = match frame[16] {
        gpu::AVAILABLE => Ok(kgl::available() as u64),
        gpu::OPEN => kgl::open(frame[0].min(u32::MAX as u64) as u32, frame[1].min(u32::MAX as u64) as u32).map(u64::from),
        gpu::SUBMIT => match (user_bytes(frame, frame[1], frame[2]), kgl::size(ctx)) {
            (Some(commands), Some((w, h))) => {
                let frame_len = w as u64 * h as u64 * 4;
                match frame[3] {
                    0 => kgl::submit(ctx, commands, None).map(|()| 0),
                    ptr => match user_bytes_mut(frame, ptr, frame_len) {
                        Some(pixels) => kgl::submit(ctx, commands, Some(pixels)).map(|()| 0),
                        None => Err("bad frame buffer".to_string()),
                    },
                }
            }
            (None, _) => Err("bad commands".to_string()),
            (_, None) => Err("no such context".to_string()),
        },
        gpu::HLSL | gpu::GLSL => match user_bytes(frame, frame[1], frame[2]) {
            Some(request) => match frame[16] {
                gpu::HLSL => kgl::hlsl(ctx, (frame[0] >> 32) as u32, request),
                _ => kgl::glsl(ctx, (frame[0] >> 32) as u32, request),
            }
            .and_then(|log| match log {
                None => Ok(0),
                Some(log) => {
                    // NUL-terminated, cut short if it doesn't fit.
                    let mut text = log.into_bytes();
                    let max = frame[4] as usize;
                    if max > 0 {
                        text.truncate(max - 1);
                        text.push(0);
                    }
                    match copy_out(frame, frame[3], frame[4], &text) {
                        u64::MAX => Err("bad log buffer".to_string()),
                        _ => Ok(1),
                    }
                }
            }),
            None => Err("bad shaders".to_string()),
        },
        gpu::CLOSE => {
            kgl::close(ctx);
            Ok(0)
        }
        _ => {
            log::warn!("gpu syscall: unknown sub-command {}", frame[16]);
            Err("unknown gpu call".to_string())
        }
    };
    frame[0] = result.unwrap_or_else(|why| fail(&why));
}

mod system {
    use kos_derive::const_unique;

    pub const POWEROFF: u64 = 0;
    pub const REBOOT: u64 = 1;

    const_unique!(POWEROFF, REBOOT);
}

#[syscall(19)]
pub fn syscall_system(frame: &mut SyscallContext) {
    use crate::arch::psci::{power_off, reboot};
    use crate::scheduler::current_uid;
    use crate::users::ROOT;
    use crate::process::shutdown_programs;
    if current_uid() != ROOT {
        frame[0] = fail("only root can do that");
        return;
    }
    match frame[16] {
        system::POWEROFF => { shutdown_programs(); power_off(); }
        system::REBOOT => { shutdown_programs(); reboot(); }
        _ => {
            log::warn!("system syscall, unknown sub-command {}", frame[16]);
            frame[0] = fail("unknown sub-command")
        }
    }
}

fn find_syscall(num: u64) -> Option<&'static SyscallEntry> {
    unsafe {
        let mut ptr = core::ptr::addr_of!(__syscalls_start);
        let end = core::ptr::addr_of!(__syscalls_end);
        while ptr < end {
            let entry = &*ptr;
            if entry.number == num {
                return Some(entry);
            }
            ptr = ptr.add(1);
        }
    }
    None
}

/// The handler's name, without the `syscall_` prefix.
pub fn syscall_name(num: u64) -> &'static str {
    find_syscall(num).map_or("unknown", |e| e.name.trim_start_matches("syscall_"))
}

#[cold]
fn strace_enter(id: TaskId, num: u64, frame: &SyscallContext) {
    let name = syscall_name(num);
    println!("strace (id {}, num {}): {} .. {} {} {} {}", id, num, name, frame[0], frame[1], frame[2], frame[3]);
}

#[cold]
fn strace_exit(id: TaskId, num: u64, frame: &SyscallContext) {
    println!("strace (id {}, num {}) = {} {}", id, num, frame[0], frame[1]);
}

pub fn dispatch_syscall(num: u64, frame: &mut SyscallContext) -> bool {
    let Some(entry) = find_syscall(num) else {
        log::warn!("unknown syscall {} from elr {:#x}", num, frame.elr);
        return false;
    };
    if let Some(counter) = crate::stats::SYSCALLS.get(num as usize) {
        crate::stats::inc(counter);
    }
    // Kernel tasks block by yielding, many times a second: that's the
    // scheduler's business (target `scheduler`), not syscall tracing.
    if num == SYS_YIELD {
        (entry.handler)(frame);
        return true;
    }
    let id = scheduler::current_pid();
    let traced = id != 0 && crate::process::is_straced(id);
    let name = entry.name.trim_start_matches("syscall_");
    // Syscalls 4-7, 12-13 and 15-18 take a sub-command in x16.
    if (4..=7).contains(&num) || (12..=13).contains(&num) || (15..=19).contains(&num) {
        log::trace!("{} (svc {}) sub={} x0={:#x} x1={:#x} x2={:#x} x3={:#x}", name, num, frame[16], frame[0], frame[1], frame[2], frame[3]);
    } else {
        log::trace!("{} (svc {}) x0={:#x} x1={:#x} x2={:#x} x3={:#x}", name, num, frame[0], frame[1], frame[2], frame[3]);
    }
    if traced { strace_enter(id, num, &frame); }
    (entry.handler)(frame);
    if traced { strace_exit(id, num, &frame); }
    log::trace!("{} -> x0={:#x}", name, frame[0]);
    true
}
