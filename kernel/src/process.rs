//! Processes: programs loaded from disk, and what each one owns.
//!
//! Every program runs in user mode (EL0) in an address space of its own,
//! built from page frames as it needs them:
//!
//! ```text
//! INTERP_BASE .. EXIT_STUB     a dynamically linked program's
//!                              interpreter, /.kos/lib/ld.so
//! EXIT_STUB                    one page holding `mov x0, #0; svc #0`,
//!                              where `_start` returns to
//! USER_BASE ..                 the program image, then its heap, which
//!           .. HEAP_LIMIT      grows as the program allocates
//!           .. STACK_LIMIT     never mapped: a stack overflow faults
//! STACK_LIMIT .. STACK_TOP     the stack: up to 8 MiB, mapped as it's used
//! ```
//!
//! Memory is only mapped when it's used, and given back when it isn't:
//! - heap pages are mapped when something is allocated in them, and
//!   unmapped (their frames freed) once everything in them is freed;
//! - the stack starts at 16 KiB, and touching the page below it faults
//!   into `grow_stack`, which maps down to there and lets the program
//!   carry on.
//!
//! Every program sees itself at the same addresses (K programs, linked to
//! run at `USER_BASE`, included) and can't see the kernel or any other
//! program. How big a program and its heap can get is only limited by
//! free memory. Each address space has an ASID (1-255), so up to 255
//! programs can run at once, and switching between them needs no TLB
//! flush.
//!
//! `alloc` hands out heap memory inside the program's address space, with
//! the bookkeeping in the kernel, out of the program's reach.
//!
//! A new program is built as a `NewProcess`, outside the process table, so
//! loading a big image never runs with IRQs masked; `start` then moves it
//! into the table. When a program's task ends, however it ends (`exit`, a
//! fault, or being killed), the scheduler calls `exited`. That only marks
//! it, since it runs mid-switch with IRQs masked; the loader task then
//! `reap`s it: closes its windows and file descriptors and frees its memory
//! and page tables.
//!
//! Every program ends with an exit status, 0-255: what it passed to `exit`
//! (0 if `_start` returned), or 130 if Ctrl+C ended it, 137 if it was
//! killed and 139 if it faulted, as Unix shells show them. `wait` returns
//! it once the program has been reaped, so whatever it wrote to files is
//! on the disk by then.
//!
//! Each program has its own file descriptors (see `fd`): 0-2 are its
//! stdin, stdout and stderr, given to it by whoever started it.

use alloc::collections::{BTreeMap, BTreeSet};
use alloc::string::String;
use alloc::vec::Vec;
use core::sync::atomic::{AtomicBool, AtomicUsize, Ordering};
use crate::arch::mmu::{self, AddressSpace, MapFlags};
use crate::mm::frame;
use crate::mm::layout::{phys_to_virt, PAGE_SIZE};
use crate::scheduler::{self, wait::WaitQueue, TaskId};
use crate::std::lock::irq_mutex::IrqMutex;
use crate::ui::window::WindowId;
use crate::users::Uid;
use crate::fd::{self, Fd};

/// Where programs are loaded. K programs are linked to run here.
pub const USER_BASE: usize = 0x5000_0000;
/// A program whose `_start` returns lands here, on an exit syscall.
pub const EXIT_STUB: usize = USER_BASE - PAGE_SIZE;
/// Where a dynamically linked program's interpreter (/.kos/lib/ld.so) is
/// loaded: below the program, up to the exit stub.
pub const INTERP_BASE: usize = 0x4000_0000;
pub const STACK_TOP: usize = 0x40_0000_0000;
/// How far the stack can grow.
pub const STACK_MAX: usize = 8 * 1024 * 1024;
pub const STACK_LIMIT: usize = STACK_TOP - STACK_MAX;
/// How much stack a program starts with.
pub const STACK_INITIAL: usize = 16 * 1024;
/// Unmapping more pages than this at once flushes the program's whole TLB
/// instead of page by page.
const FLUSH_ALL_PAGES: usize = 64;
/// The image and heap must end below this; the rest, up to the stack, is
/// never mapped.
pub const HEAP_LIMIT: usize = 0x30_0000_0000;
/// The heap's address range grows by at least this much at a time (pages
/// are only mapped as they're allocated).
const HEAP_GROW: usize = 64 * 1024;
/// mmap's region, between the heap and the stack: pages in it are mapped
/// the first time they're touched.
pub const MMAP_BASE: usize = HEAP_LIMIT;
pub const MMAP_LIMIT: usize = 0x3F_0000_0000;
/// mmap's protections (as the libc's sys/mman.h).
pub const PROT_READ: u8 = 1;
pub const PROT_WRITE: u8 = 2;
pub const PROT_EXEC: u8 = 4;
/// ASIDs 1..=255 go to programs (0 is the kernel's).
pub const MAX_PROGRAMS: usize = 255;
/// `mov x0, #0`, then `svc #0`: returning from `_start` exits with 0.
const EXIT_CODE: [u32; 2] = [0xd280_0000, 0xd400_0001];
/// Exit statuses for programs that didn't call `exit`.
pub const STATUS_INTERRUPTED: i32 = 130;
pub const STATUS_KILLED: i32 = 137;
pub const STATUS_FAULTED: i32 = 139;
/// How many file descriptors a program can have open.
pub const MAX_FDS: usize = 64;
/// How many ended programs' exit statuses are kept for `wait`.
const STATUSES_KEPT: usize = 256;

pub type Pid = u64;

/// How a program is connected to the console.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Console {
    /// Started with `run`: the shell waits for it, and it gets the
    /// keyboard and the screen.
    Foreground,
    /// Started from the Programs window: its output shows in the Terminal,
    /// but it gets no input.
    Output,
    /// Started with `bg`: no input, and its output is thrown away.
    Detached,
}

impl Console {
    pub fn name(self) -> &'static str {
        match self {
            Console::Foreground => "fg",
            Console::Output => "window",
            Console::Detached => "bg",
        }
    }
}

#[derive(Clone, Copy, PartialEq, Eq)]
pub enum WindowKind {
    /// Labels and buttons (`ui::window::open_window`).
    Widgets,
    Canvas,
}

// ---- a program's memory ------------------------------------------------------

/// An address space and the page frames mapped into it. Dropping it frees
/// both; nothing may be running in it by then.
///
/// After `fork`, parent and child share their frames: every writable page
/// is mapped read-only in both and listed in `cow`, and the first write to
/// one (a permission fault, from the program or from the kernel writing to
/// it during a syscall) gives the writer its own copy (`make_private`).
/// `SHARED` counts how many address spaces hold each shared frame, so it's
/// only freed when the last one lets go.
struct Memory {
    space: AddressSpace,
    /// Every page mapped: virtual address -> frame.
    pages: BTreeMap<usize, usize>,
    /// Pages mapped read-only because their frame was shared by `fork`:
    /// writing to one copies it.
    cow: BTreeSet<usize>,
    /// The ASID it runs under, once it's a process's (for TLB flushes).
    asid: u16,
}

/// Frames shared by more than one address space (after `fork`): frame ->
/// how many hold it. A frame not in here has one owner.
static SHARED: IrqMutex<BTreeMap<usize, u32>> = IrqMutex::new(BTreeMap::new());

/// Lets go of frame `pa`: frees it, unless another address space still
/// shares it.
fn release_frame(pa: usize) {
    {
        let mut shared = SHARED.lock();
        if let Some(n) = shared.get_mut(&pa) {
            *n -= 1;
            if *n == 1 {
                shared.remove(&pa);
            }
            return;
        }
    }
    frame::free(pa);
}

// ---- pages of files, shared ------------------------------------------------------

/// Pages of files that programs map (`map_file`): the dynamic linker maps
/// libraries' segments from here, so every program using libc.dylib
/// shares one copy of its code (and of its data until it writes to it,
/// copy-on-write). Keyed by the file's path; each page is checked against
/// the file as it's mapped, so a file that changed gets fresh pages (the
/// old ones stay with whoever has them mapped). The cache holds one
/// reference to each frame (`SHARED` counts the rest), and keeps at most
/// `PAGE_CACHE_MAX` pages, dropping the files used longest ago.
struct CachedFile {
    /// File page index -> frame.
    pages: BTreeMap<usize, usize>,
    last_used: u64,
}

static PAGE_CACHE: IrqMutex<(BTreeMap<String, CachedFile>, u64)> = IrqMutex::new((BTreeMap::new(), 0));
const PAGE_CACHE_MAX: usize = 32 * 1024 * 1024 / PAGE_SIZE;

/// Frames holding pages `first..first+count` of file `path` (contents
/// `data`), one more holder each for the caller to map (`SHARED`). A page
/// past the end of the file is None. None if memory ran out.
fn cached_file_pages(path: &str, data: &[u8], first: usize, count: usize) -> Option<Vec<Option<usize>>> {
    let mut cache = PAGE_CACHE.lock();
    let (files, clock) = &mut *cache;
    *clock += 1;
    let now = *clock;
    let file = files.entry(String::from(path)).or_insert_with(|| CachedFile { pages: BTreeMap::new(), last_used: now });
    file.last_used = now;
    let mut out = Vec::with_capacity(count);
    for idx in first..first + count {
        let start = idx * PAGE_SIZE;
        if start >= data.len() {
            out.push(None);
            continue;
        }
        let bytes = &data[start..data.len().min(start + PAGE_SIZE)];
        let same = |pa: usize| {
            let page = unsafe { core::slice::from_raw_parts(phys_to_virt(pa) as *const u8, PAGE_SIZE) };
            page[..bytes.len()] == *bytes && page[bytes.len()..].iter().all(|&b| b == 0)
        };
        let pa = match file.pages.get(&idx).copied() {
            Some(pa) if same(pa) => pa,
            old => {
                let Some(pa) = frame::alloc_zeroed() else {
                    out.into_iter().flatten().for_each(release_frame);
                    return None;
                };
                let va = phys_to_virt(pa);
                unsafe { core::ptr::copy_nonoverlapping(bytes.as_ptr(), va as *mut u8, bytes.len()) };
                // Code may be run from it (in every program that maps it).
                mmu::sync_icache(va, PAGE_SIZE);
                file.pages.insert(idx, pa);
                if let Some(old) = old {
                    release_frame(old);
                }
                pa
            }
        };
        *SHARED.lock().entry(pa).or_insert(1) += 1;
        out.push(Some(pa));
    }
    // Over the limit: drop the files used longest ago (not this one).
    let mut total: usize = files.values().map(|f| f.pages.len()).sum();
    while total > PAGE_CACHE_MAX {
        let Some(oldest) = files.iter().filter(|(k, _)| k.as_str() != path).min_by_key(|(_, f)| f.last_used).map(|(k, _)| k.clone()) else { break };
        let gone = files.remove(&oldest).unwrap();
        total -= gone.pages.len();
        gone.pages.into_values().for_each(release_frame);
    }
    Some(out)
}

/// How many pages the file cache holds, and in how many files.
pub fn page_cache_stats() -> (usize, usize) {
    let cache = PAGE_CACHE.lock();
    (cache.0.values().map(|f| f.pages.len()).sum(), cache.0.len())
}

/// Maps `len` bytes of open file `fd` from `offset` at `addr` (both
/// page-aligned), inside a region the caller mmap'd: the pages are the
/// file cache's, shared with every other program mapping the same pages
/// of the same file, read-only until written to (then copied). Pages past
/// the end of the file read as zeros. Their protection stays the region's.
pub fn map_file(fd: u64, offset: usize, len: usize, addr: usize) -> Result<(), &'static str> {
    if len == 0 || addr % PAGE_SIZE != 0 || offset % PAGE_SIZE != 0 {
        return Err("address, offset or length not page-aligned");
    }
    let end = addr.checked_add(page_up(len)).ok_or("address out of range")?;
    if addr < MMAP_BASE || end > MMAP_LIMIT {
        return Err("address out of range");
    }
    let count = page_up(len) / PAGE_SIZE;
    // Every page in an mmap'd region; the first's protection for them all.
    let prot = with_current(|p| {
        let first = map_prot(&p.maps, addr)?;
        (addr..end).step_by(PAGE_SIZE).all(|va| map_prot(&p.maps, va).is_some()).then_some(first)
    }).ok_or("not a program")?.ok_or("not inside a mapped region")?;
    let object = fd_get(fd).ok_or("bad file descriptor")?;
    let frames = object
        .with_file_contents(|path, data| cached_file_pages(path, data, offset / PAGE_SIZE, count))
        .ok_or("not a file open for reading")?
        .ok_or("out of memory")?;
    let flags = map_flags(prot);
    let done = with_current(|p| {
        let asid = p.asid;
        p.memory.unmap_range(addr, end, asid);
        for (i, pa) in frames.iter().enumerate() {
            let Some(pa) = *pa else { continue };
            let va = addr + i * PAGE_SIZE;
            p.memory.map_frame(va, pa, flags);
            // Read-only, so the first write copies it.
            if let Some(entry) = p.memory.space.page_entry(va) {
                p.memory.space.set_page_entry(va, prot_entry(entry, prot, true));
            }
            p.memory.cow.insert(va);
        }
        mmu::flush_asid(asid);
    });
    if done.is_none() {
        frames.into_iter().flatten().for_each(release_frame);
        return Err("not a program");
    }
    Ok(())
}

const fn page_down(va: usize) -> usize {
    va & !(PAGE_SIZE - 1)
}

const fn page_up(va: usize) -> usize {
    (va + PAGE_SIZE - 1) & !(PAGE_SIZE - 1)
}

impl Memory {
    fn new() -> Self {
        Self { space: AddressSpace::new(), pages: BTreeMap::new(), cow: BTreeSet::new(), asid: 0 }
    }

    fn page_at(&self, va: usize) -> Option<usize> {
        self.pages.get(&page_down(va)).copied()
    }

    /// Maps the physical frame `pa` at `va` (page-aligned), taking it over.
    fn map_frame(&mut self, va: usize, pa: usize, flags: MapFlags) {
        self.space.map(va, pa, PAGE_SIZE, flags);
        self.pages.insert(va, pa);
    }

    /// How many pages of `va..va+len` aren't mapped yet.
    fn missing_pages(&self, va: usize, len: usize) -> usize {
        (page_down(va)..va + len).step_by(PAGE_SIZE).filter(|&p| self.page_at(p).is_none()).count()
    }

    /// Maps the pages of `va..va+len` that aren't mapped yet onto `frames`
    /// (zeroed ones, one per missing page; see `missing_pages`).
    fn map_frames(&mut self, va: usize, len: usize, mut frames: Vec<usize>, flags: MapFlags) {
        for page in (page_down(va)..va + len).step_by(PAGE_SIZE) {
            if self.page_at(page).is_none() {
                let pa = frames.pop().expect("too few frames for the missing pages");
                self.map_frame(page, pa, flags);
            }
        }
        // Spares, if a page was mapped meanwhile.
        frames.into_iter().for_each(frame::free);
    }

    /// Unmaps every page in `start..end` (page-aligned) and frees its
    /// frame, once the TLB (tagged `asid`) has forgotten it.
    fn unmap_range(&mut self, start: usize, end: usize, asid: u16) {
        let pages: Vec<usize> = self.pages.range(start..end).map(|(&va, _)| va).collect();
        let flush_each = pages.len() <= FLUSH_ALL_PAGES;
        let mut freed = Vec::with_capacity(pages.len());
        for va in pages {
            self.space.unmap_page(va);
            self.cow.remove(&va);
            freed.push(self.pages.remove(&va).unwrap());
            if flush_each {
                mmu::flush_page(asid, va);
            }
        }
        if !flush_each {
            mmu::flush_asid(asid);
        }
        freed.into_iter().for_each(release_frame);
    }

    /// Makes the page at `va` (page-aligned) writable again if `fork`
    /// shared it: if its frame is still shared, the page gets a copy of
    /// its own. True if the page is now writable (another thread may have
    /// done it first); false if it isn't a shared page, or memory ran out.
    fn make_private(&mut self, va: usize) -> bool {
        let Some(entry) = self.space.page_entry(va) else { return false };
        if !self.cow.contains(&va) {
            return mmu::entry_writable(entry);
        }
        let pa = mmu::entry_pa(entry);
        let mut new_pa = pa;
        {
            let mut shared = SHARED.lock();
            if let Some(n) = shared.get_mut(&pa) {
                let Some(copy) = frame::alloc() else { return false };
                let dst = phys_to_virt(copy);
                unsafe { core::ptr::copy_nonoverlapping(phys_to_virt(pa) as *const u8, dst as *mut u8, PAGE_SIZE) };
                if mmu::entry_user_executable(entry) {
                    mmu::sync_icache(dst, PAGE_SIZE);
                }
                *n -= 1;
                if *n == 1 {
                    shared.remove(&pa);
                }
                new_pa = copy;
            }
        }
        self.space.set_page_entry(va, mmu::entry_with(entry, new_pa, true));
        self.pages.insert(va, new_pa);
        self.cow.remove(&va);
        mmu::flush_page(self.asid, va);
        true
    }

    /// `make_private` for every shared page of `va..va+len`.
    fn make_range_private(&mut self, va: usize, len: usize) -> bool {
        if self.cow.is_empty() {
            return true;
        }
        let shared: Vec<usize> = self.cow.range(page_down(va)..va + len).copied().collect();
        shared.into_iter().all(|page| self.make_private(page))
    }

    /// A copy of this address space for a forked child, sharing every
    /// frame: writable pages become read-only (copy-on-write) in both.
    /// The caller flushes this one's TLB entries.
    fn fork(&mut self) -> Memory {
        let mut child = Memory::new();
        let mut shared = SHARED.lock();
        for (&va, &pa) in &self.pages {
            let Some(mut entry) = self.space.page_entry(va) else { continue };
            if mmu::entry_writable(entry) {
                entry = mmu::entry_with(entry, pa, false);
                self.space.set_page_entry(va, entry);
                self.cow.insert(va);
            }
            if self.cow.contains(&va) {
                child.cow.insert(va);
            }
            child.space.set_page_entry(va, entry);
            child.pages.insert(va, pa);
            *shared.entry(pa).or_insert(1) += 1;
        }
        child
    }

    /// Makes sure every page of `va..va+len` is mapped, mapping zeroed
    /// pages where none are. False if memory ran out.
    fn map_range(&mut self, va: usize, len: usize, flags: MapFlags) -> bool {
        let mut page = va & !(PAGE_SIZE - 1);
        while page < va + len {
            if self.page_at(page).is_none() {
                let Some(pa) = frame::alloc_zeroed() else { return false };
                self.map_frame(page, pa, flags);
            }
            page += PAGE_SIZE;
        }
        true
    }

    /// Whether all of `va..va+len` is mapped.
    fn is_mapped(&self, va: usize, len: usize) -> bool {
        let Some(end) = va.checked_add(len) else { return false };
        let mut page = va & !(PAGE_SIZE - 1);
        while page < end {
            if self.page_at(page).is_none() {
                return false;
            }
            page += PAGE_SIZE;
        }
        true
    }

    /// Copies from `va` (all mapped) into `buf`, through the kernel's view
    /// of the frames.
    fn read(&self, va: usize, buf: &mut [u8]) -> bool {
        let mut done = 0;
        while done < buf.len() {
            let at = va + done;
            let Some(pa) = self.page_at(at) else { return false };
            let offset = at % PAGE_SIZE;
            let n = (PAGE_SIZE - offset).min(buf.len() - done);
            let src = phys_to_virt(pa) + offset;
            unsafe { core::ptr::copy_nonoverlapping(src as *const u8, buf[done..].as_mut_ptr(), n) };
            done += n;
        }
        true
    }

    /// Copies `bytes` to `va` (already mapped) through the kernel's view of
    /// the frames, a page at a time, and makes it visible to instruction
    /// fetch, since it may be code.
    fn write(&mut self, va: usize, bytes: &[u8]) -> bool {
        if !self.make_range_private(va, bytes.len()) {
            return false;
        }
        let mut done = 0;
        while done < bytes.len() {
            let at = va + done;
            let Some(pa) = self.page_at(at) else { return false };
            let offset = at % PAGE_SIZE;
            let n = (PAGE_SIZE - offset).min(bytes.len() - done);
            let dst = phys_to_virt(pa) + offset;
            unsafe { core::ptr::copy_nonoverlapping(bytes[done..].as_ptr(), dst as *mut u8, n) };
            mmu::sync_icache(dst, n);
            done += n;
        }
        true
    }
}

impl Drop for Memory {
    fn drop(&mut self) {
        for &pa in self.pages.values() {
            release_frame(pa);
        }
        // `space` frees its page tables when it's dropped, after this.
    }
}

// ---- the program heap ----------------------------------------------------------

/// A first-fit heap over part of the program's address space. Only the
/// kernel sees the bookkeeping, so a program can't corrupt it.
#[derive(Clone)]
struct UserHeap {
    /// Free ranges, start -> length, never touching each other.
    free: BTreeMap<usize, usize>,
    /// Allocations, start -> length.
    used: BTreeMap<usize, usize>,
    total: usize,
    in_use: usize,
}

impl UserHeap {
    const fn empty() -> Self {
        Self { free: BTreeMap::new(), used: BTreeMap::new(), total: 0, in_use: 0 }
    }

    fn new(start: usize, end: usize) -> Self {
        let mut heap = Self::empty();
        if end > start {
            heap.add(start, end - start);
        }
        heap
    }

    fn alloc(&mut self, size: usize) -> Option<usize> {
        let size = Self::rounded(size)?;
        let (&start, &len) = self.free.iter().find(|(_, len)| **len >= size)?;
        self.free.remove(&start);
        if len > size {
            self.free.insert(start + size, len - size);
        }
        self.used.insert(start, size);
        self.in_use += size;
        Some(start)
    }

    /// What `alloc(size)` really takes.
    fn rounded(size: usize) -> Option<usize> {
        Some(size.max(1).checked_add(15)? & !15)
    }

    fn free(&mut self, ptr: usize) -> bool {
        self.release(ptr).is_some()
    }

    /// Frees an allocation and returns the whole free range it's now part
    /// of, as (start, length).
    fn release(&mut self, ptr: usize) -> Option<(usize, usize)> {
        let len = self.used.remove(&ptr)?;
        self.in_use -= len;
        Some(self.insert_free(ptr, len))
    }

    /// Adds fresh memory at `start..start+len` (the heap grew).
    fn add(&mut self, start: usize, len: usize) {
        self.total += len;
        self.insert_free(start, len);
    }

    /// Marks `start..start+len` free, merging it with the free ranges on
    /// either side, and returns the merged range.
    fn insert_free(&mut self, start: usize, len: usize) -> (usize, usize) {
        let (mut start, mut len) = (start, len);
        if let Some(next_len) = self.free.remove(&(start + len)) {
            len += next_len;
        }
        if let Some((&prev, &prev_len)) = self.free.range(..start).next_back() {
            if prev + prev_len == start {
                self.free.remove(&prev);
                start = prev;
                len += prev_len;
            }
        }
        self.free.insert(start, len);
        (start, len)
    }

    /// The size of the free range at the very end of the heap (which ends
    /// at `end`), if there is one.
    fn free_at_end(&self, end: usize) -> usize {
        self.free.iter().next_back().filter(|(s, l)| **s + **l == end).map_or(0, |(_, l)| *l)
    }
}

// ---- processes ------------------------------------------------------------------

struct Process {
    pid: Pid,
    name: String,
    args: String,
    /// argv[0], argv[1], ..., each ending in a NUL (`args` syscall 1).
    argv: Vec<u8>,
    /// Its environment: "NAME=value" strings, each ending in a NUL.
    env: Vec<u8>,
    /// The program that started it, or 0 if the shell or desktop did.
    parent: TaskId,
    /// Its process group and session (the ids of their leaders), as on
    /// Unix: a terminal's Ctrl+C signals its foreground group, and hanging
    /// it up signals its session.
    pgid: TaskId,
    sid: TaskId,
    /// Its TLS image (PT_TLS), which every new thread's TLS block copies.
    tls: crate::loader::elf::TlsImage,
    /// What its interpreter needs to know, if it's dynamically linked.
    dl: crate::loader::elf::DlInfo,
    /// The file it was loaded from, as an absolute path (EXE_PATH).
    exe: String,
    /// Its current folder: where its relative paths start.
    cwd: String,
    task: TaskId,
    /// Who it acts as: who started it, unless it changed (`set_uid`).
    uid: Uid,
    /// Who started it. Only programs root started can change `uid`.
    real_uid: Uid,
    /// Started in the background by root, or by such a program: logging
    /// out leaves it running (a server like sshd).
    daemon: bool,
    /// Its task has ended; waiting to be reaped.
    exited: bool,
    console: Console,
    asid: u16,
    memory: Memory,
    heap: UserHeap,
    /// Where the heap's mapped memory ends; it grows from here.
    heap_end: usize,
    /// Its mmap regions: start -> (length, PROT_* bits), page-aligned and
    /// never overlapping.
    maps: BTreeMap<usize, (usize, u8)>,
    /// Signals (bit n = signal n) sent to the program but not yet
    /// delivered to any of its threads, with a handler in the program, and
    /// ignored. (Each thread has its own blocked mask: see `Thread`.)
    sig_pending: u32,
    sig_handled: u32,
    sig_ignored: u32,
    /// Where the libc's handler dispatcher is (0: none set up).
    sig_entry: usize,
    /// Signals whose handler runs on the thread's alternate stack (SA_ONSTACK).
    sig_onstack: u32,
    /// Which signal frame its libc's dispatcher takes (SIG_SETUP): 0, a
    /// program built before 2026-12-28 (`LegacySigContext` in x1, and no
    /// fault signals); SIG_ABI_UCONTEXT, a siginfo_t and a ucontext_t.
    sig_abi: u64,
    /// Counted in PENDING_PROGRAMS: something is pending for it or one of
    /// its threads.
    sig_counted: bool,
    /// Its threads still running (the first is the one it started with,
    /// until that one ends). The program has ended once there are none.
    threads: Vec<Thread>,
    windows: Vec<(WindowId, WindowKind)>,
    /// The last HTTP response it asked for, until it asks for another.
    http: Option<HttpReply>,
    /// Why its last network or process call failed.
    last_error: String,
    /// Its exit status, once it's known.
    status: Option<i32>,
    /// Its file descriptors, by number.
    fds: Vec<Option<Fd>>,
    /// Which of them exec closes (bit n = descriptor n: FD_CLOEXEC).
    cloexec: u64,
    /// Wether or not to trace syscalls, default false
    straced: bool,
}

/// One thread of a program: a scheduler task in its address space.
struct Thread {
    tid: TaskId,
    /// Signals sent to this thread alone (pthread_kill), and the ones it
    /// blocks.
    sig_pending: u32,
    sig_blocked: u32,
    /// While in sigsuspend: the mask to go back to once a handler is done.
    sig_restore: Option<u32>,
    /// While in sigwait: the signals it waits for, which are queued even
    /// when the program has no handler for them.
    sig_waiting: u32,
    /// Where to write 0 (and futex-wake) when it ends, for pthread_join.
    clear_tid: usize,
    /// Its alternate signal stack (sigaltstack): start and size, 0 for none.
    alt_stack: (usize, usize),
}

impl Thread {
    fn new(tid: TaskId, blocked: u32) -> Self {
        Self { tid, sig_pending: 0, sig_blocked: blocked, sig_restore: None, sig_waiting: 0, clear_tid: 0, alt_stack: (0, 0) }
    }
}

/// How many threads a program may have.
pub const MAX_THREADS: usize = 256;

/// An HTTP response kept for a program to copy out piece by piece.
pub struct HttpReply {
    pub body: Vec<u8>,
    /// "Name: value\n" lines.
    pub headers: String,
}

struct Table {
    processes: Vec<Process>,
    /// Reaped programs' exit statuses, the newest last.
    statuses: alloc::collections::VecDeque<(TaskId, i32)>,
    /// Programs `reap` has taken out of `processes` but not yet given a
    /// status in `statuses`: still around, as far as waiting goes.
    reaping: Vec<TaskId>,
    /// Which ASIDs are taken (bit n = ASID n; 0 is the kernel's).
    asids: [u64; 4],
    next_pid: Pid,
}

impl Table {
    fn take_asid(&mut self) -> Option<u16> {
        let asid = (1..=MAX_PROGRAMS).find(|&a| self.asids[a / 64] & (1 << (a % 64)) == 0)?;
        self.asids[asid / 64] |= 1 << (asid % 64);
        Some(asid as u16)
    }

    fn release_asid(&mut self, asid: u16) {
        let a = asid as usize;
        self.asids[a / 64] &= !(1 << (a % 64));
    }
}

static TABLE: IrqMutex<Table> = IrqMutex::new(Table { processes: Vec::new(), statuses: alloc::collections::VecDeque::new(), reaping: Vec::new(), asids: [1, 0, 0, 0], next_pid: 1 });
/// Woken when a program exits, and when it's been reaped.
pub static EXITED: WaitQueue = WaitQueue::new();
/// Some program has exited and not been reaped yet.
static TO_REAP: AtomicBool = AtomicBool::new(false);
/// Ctrl+C killed the foreground program.
static INTERRUPTED: AtomicBool = AtomicBool::new(false);

/// A program being loaded: its address space, not yet in the table or
/// running. Dropping it frees everything.
pub struct NewProcess {
    name: String,
    /// What followed the program's name on the command line.
    args: String,
    /// See `Process::argv`, `env`, `parent` and `tls`.
    argv: Vec<u8>,
    env: Vec<u8>,
    parent: TaskId,
    /// Its process group and session: 0 for its own (see `Process`).
    pgid: TaskId,
    sid: TaskId,
    tls: crate::loader::elf::TlsImage,
    dl: crate::loader::elf::DlInfo,
    exe: String,
    /// Its current folder to start with.
    cwd: String,
    console: Console,
    /// Who it acts as.
    uid: Uid,
    /// See `Process::daemon`.
    daemon: bool,
    memory: Memory,
    /// Its stdin, stdout and stderr.
    stdio: [Fd; 3],
}

impl NewProcess {
    /// An empty address space with just the start of the stack and the
    /// exit stub, for a program acting as `uid`. None if memory ran out.
    pub fn new(name: &str, console: Console, uid: Uid) -> Option<Self> {
        let mut memory = Memory::new();
        if !memory.map_range(STACK_TOP - STACK_INITIAL, STACK_INITIAL, MapFlags::USER_RW)
            || !memory.map_range(EXIT_STUB, PAGE_SIZE, MapFlags::USER_RWX)
            || !memory.write(EXIT_STUB, &exit_code_bytes()) {
            return None;
        }
        // A program in the background has nowhere to print or read from.
        let stdio = if console == Console::Detached { [fd::null(), fd::null(), fd::null()] } else { [fd::console(), fd::console(), fd::console()] };
        let mut argv = Vec::from(name.as_bytes());
        argv.push(0);
        Some(Self { name: String::from(name), args: String::new(), argv, env: Vec::new(), parent: 0, pgid: 0, sid: 0, tls: Default::default(), dl: Default::default(), exe: String::new(), cwd: String::from("/"), console, uid, daemon: false, memory, stdio })
    }

    /// Makes the calling task its parent if that's a program, and gives it
    /// the caller's environment (or, from the shell or desktop, the
    /// default one: PATH, HOME, USER and LOGNAME).
    pub fn inherit_from_caller(&mut self) {
        if !scheduler::can_yield() {
            return;
        }
        let me = scheduler::current_pid();
        match env() {
            Some(env) => {
                self.parent = me;
                self.env = env;
                // It joins its starter's group and session.
                if let Some((_, pgid, sid)) = ids(me) {
                    self.pgid = pgid;
                    self.sid = sid;
                }
            }
            None => self.env = default_env(self.uid),
        }
    }

    /// Its TLS image, for TLS_INFO.
    pub fn set_tls(&mut self, tls: crate::loader::elf::TlsImage) {
        self.tls = tls;
    }

    /// What its interpreter needs to know (DL_INFO).
    pub fn set_dl(&mut self, dl: crate::loader::elf::DlInfo) {
        self.dl = dl;
    }

    /// The file it's loaded from (EXE_PATH).
    pub fn set_exe(&mut self, path: &str) {
        self.exe = String::from(path);
    }

    /// Copies from its memory at `va` into `buf`. False if not all mapped.
    pub fn read(&self, va: usize, buf: &mut [u8]) -> bool {
        self.memory.read(va, buf)
    }

    /// Gives it argv (NUL-ended strings, argv[0] first) and the `args`
    /// text that goes with it: argv[1..], space-separated.
    pub fn set_argv(&mut self, argv: &[u8]) {
        self.argv = Vec::from(argv);
        if self.argv.last().is_some_and(|&b| b != 0) {
            self.argv.push(0);
        }
        let words: Vec<&str> = self.argv.split(|&b| b == 0).skip(1).filter_map(|w| core::str::from_utf8(w).ok()).collect();
        self.args = words.join(" ").trim_end().into();
    }

    /// Gives it an environment ("NAME=value" strings, each NUL-ended)
    /// instead of its starter's.
    pub fn set_env(&mut self, env: &[u8]) {
        self.env = Vec::from(env);
        if self.env.last().is_some_and(|&b| b != 0) {
            self.env.push(0);
        }
    }

    /// Gives the program its stdin, stdout and stderr.
    pub fn set_stdio(&mut self, stdio: [Fd; 3]) {
        self.stdio = stdio;
    }

    /// Starts it in folder `cwd` (absolute).
    pub fn set_cwd(&mut self, cwd: &str) {
        self.cwd = String::from(cwd);
    }

    /// Makes it a daemon: logging out leaves it running.
    pub fn set_daemon(&mut self) {
        self.daemon = true;
    }

    /// Gives the program its command-line arguments (`args` syscall).
    /// argv becomes its name and the words of `args`.
    pub fn set_args(&mut self, args: &str) {
        self.args = String::from(args);
        self.argv.truncate(self.argv.iter().position(|&b| b == 0).map_or(0, |i| i + 1));
        for word in args.split_whitespace() {
            self.argv.extend_from_slice(word.as_bytes());
            self.argv.push(0);
        }
    }
}

/// The environment a program the shell or desktop starts gets.
fn default_env(uid: Uid) -> Vec<u8> {
    let user = crate::users::name_of(uid);
    let home = if uid == crate::users::ROOT { String::from("/") } else { alloc::format!("/home/{}", user) };
    alloc::format!("PATH=/bin\0HOME={}\0USER={}\0LOGNAME={}\0", home, user, user).into_bytes()
}

fn exit_code_bytes() -> [u8; 8] {
    let mut bytes = [0; 8];
    bytes[..4].copy_from_slice(&EXIT_CODE[0].to_le_bytes());
    bytes[4..].copy_from_slice(&EXIT_CODE[1].to_le_bytes());
    bytes
}

impl crate::loader::ProgramMemory for NewProcess {
    fn map(&mut self, va: usize, len: usize) -> Result<(), &'static str> {
        let end = va.checked_add(len).ok_or("address out of range")?;
        let program = va >= USER_BASE && end <= HEAP_LIMIT;
        let interp = va >= INTERP_BASE && end <= EXIT_STUB;
        if !program && !interp {
            return Err("address out of range");
        }
        if self.memory.map_range(va, len, MapFlags::USER_RWX) { Ok(()) } else { Err("out of memory") }
    }

    fn write(&mut self, va: usize, bytes: &[u8]) -> Result<(), &'static str> {
        if self.memory.write(va, bytes) { Ok(()) } else { Err("writing to unmapped memory") }
    }
}

/// Starts a loaded program at `entry`; its image ends at `image_end`, and
/// its heap starts after that. Fails if 255 programs are already running.
pub fn start(new: NewProcess, entry: usize, image_end: usize, tp: usize) -> Result<TaskId, &'static str> {
    start_with(new, entry, image_end, tp, false)
}

fn start_with(new: NewProcess, entry: usize, image_end: usize, tp: usize, straced: bool) -> Result<TaskId, &'static str> {
    let heap_start = (image_end + PAGE_SIZE - 1) & !(PAGE_SIZE - 1);
    let NewProcess { name, args, argv, env, parent, pgid, sid, tls, dl, exe, cwd, console, uid, daemon, memory, stdio } = new;
    let fds = stdio.into_iter().map(Some).collect();
    let mut memory = Some(memory);
    // It's added to the table before the lock is released, so even if it
    // runs at once on a program core and exits, `exited` finds it.
    crate::arch::irq::without_irqs(|| {
        let mut table = TABLE.lock();
        let asid = table.take_asid().ok_or("too many programs are running")?;
        let mut memory = memory.take().unwrap();
        memory.asid = asid;
        let ttbr0 = mmu::ttbr0_value(&memory.space, asid);
        let task = scheduler::spawn_user(&name, entry, STACK_TOP, EXIT_STUB, ttbr0, uid, tp as u64);
        let pid = table.next_pid;
        table.next_pid += 1;
        table.processes.push(Process {
            pid,
            name,
            args,
            argv,
            env,
            parent,
            // A program the shell or desktop starts leads a group and a
            // session of its own.
            pgid: if pgid == 0 { task } else { pgid },
            sid: if sid == 0 { task } else { sid },
            tls,
            dl,
            exe,
            cwd,
            task,
            uid,
            real_uid: uid,
            daemon,
            exited: false,
            console,
            asid,
            memory,
            heap: UserHeap::new(heap_start, heap_start),
            heap_end: heap_start,
            maps: BTreeMap::new(),
            sig_pending: 0,
            sig_handled: 0,
            sig_ignored: 0,
            sig_entry: 0,
            sig_onstack: 0,
            sig_abi: 0,
            sig_counted: false,
            threads: alloc::vec![Thread::new(task, 0)],
            windows: Vec::new(),
            http: None,
            last_error: String::new(),
            status: None,
            fds,
            cloexec: 0,
            straced,
        });
        Ok(task)
    })
    // If it failed, `memory` (still Some) is dropped here, outside the lock.
}

/// `start`, with its syscalls traced from the first one (`strace`).
pub fn start_straced(new: NewProcess, entry: usize, image_end: usize, tp: usize) -> Result<TaskId, &'static str> {
    start_with(new, entry, image_end, tp, true)
}

/// Called by the scheduler when task `id` ends, mid-switch with IRQs
/// masked: if it was a program, marks it for `reap`.
pub fn exited(id: TaskId) {
    let (thread, program) = {
        let mut table = TABLE.lock();
        match table.processes.iter_mut().find(|p| p.threads.iter().any(|t| t.tid == id)) {
            Some(p) => {
                p.threads.retain(|t| t.tid != id);
                update_pending(p);
                // The program ends with its last thread.
                p.exited = p.threads.is_empty();
                (true, p.exited)
            }
            None => (false, false),
        }
    };
    if program {
        TO_REAP.store(true, Ordering::Release);
    }
    // Also wakes an exec waiting for the program's other threads to end.
    if thread {
        EXITED.wake_all();
    }
}

/// Whether some exited program is waiting for `reap`.
pub fn needs_reaping() -> bool {
    TO_REAP.load(Ordering::Acquire)
}

/// Cleans up after every exited program: closes its windows and frees its
/// memory and page tables. Runs on a kernel task, so TTBR0 no longer
/// points at any of them.
pub fn reap() {
    TO_REAP.store(false, Ordering::Release);
    loop {
        let mut process = {
            let mut table = TABLE.lock();
            let Some(i) = table.processes.iter().position(|p| p.exited) else { return };
            let process = table.processes.swap_remove(i);
            table.reaping.push(process.task);
            process
        };
        // Closing its files writes them back, which waits for the disk.
        process.fds.clear();
        for &(id, kind) in &process.windows {
            match kind {
                WindowKind::Widgets => crate::ui::window::close_window(id),
                WindowKind::Canvas => crate::ui::apps::canvas::close(id),
            }
        }
        crate::net::close_owned_by(process.task);
        crate::sound::task_ended(process.task);
        crate::drivers::virtio::kgl::task_ended(process.task);
        log::debug!("reaped '{}' (pid {}): {} KiB of memory, {} windows", process.name, process.pid,
            process.memory.pages.len() * PAGE_SIZE / 1024, process.windows.len());
        mmu::flush_asid(process.asid);
        let asid = process.asid;
        let (task, status, parent) = (process.task, process.status.unwrap_or(STATUS_KILLED), process.parent);
        if process.sig_counted {
            PENDING_PROGRAMS.fetch_sub(1, Ordering::AcqRel);
        }
        futex_forget(process.task);
        crate::timers::forget(process.task, false);
        // Frees its pages and page tables, outside the lock.
        drop(process);
        {
            let mut table = TABLE.lock();
            table.release_asid(asid);
            if table.statuses.len() == STATUSES_KEPT {
                table.statuses.pop_front();
            }
            table.statuses.push_back((task, status));
            table.reaping.retain(|&t| t != task);
        }
        if parent != 0 {
            let _ = signal(parent, SIGCHLD);
        }
        EXITED.wake_all();
        // The kernel's console readers wait while a foreground program
        // has the console.
        crate::drivers::uart::wake_reader();
    }
}

/// Runs `f` on the calling program's process, or returns None if the
/// caller isn't a program.
fn with_current<R>(f: impl FnOnce(&mut Process) -> R) -> Option<R> {
    let id = scheduler::current_pid();
    if id == 0 {
        return None;
    }
    let mut table = TABLE.lock();
    table.processes.iter_mut().find(|p| p.task == id).map(f)
}

/// Zeroed frames, or None (with none taken) if memory ran out. Zeroing
/// takes a while, so callers get them before taking the table's lock.
fn zeroed_frames(count: usize) -> Option<Vec<usize>> {
    let mut frames = Vec::with_capacity(count);
    for _ in 0..count {
        match frame::alloc_zeroed() {
            Some(pa) => frames.push(pa),
            None => {
                frames.into_iter().for_each(frame::free);
                return None;
            }
        }
    }
    Some(frames)
}

/// Allocates `size` bytes of the calling program's heap, growing it if
/// need be, and maps any of its pages that aren't yet. Returns its address
/// in the program, or None.
pub fn alloc(size: usize) -> Option<usize> {
    let rounded = UserHeap::rounded(size)?;
    let (ptr, missing) = with_current(|p| {
        let ptr = match p.heap.alloc(size) {
            Some(ptr) => ptr,
            None => {
                // Grow the heap's range; the free range at its end, if
                // any, counts towards it.
                let short = rounded.saturating_sub(p.heap.free_at_end(p.heap_end));
                let grow = page_up(short).max(HEAP_GROW);
                if p.heap_end.checked_add(grow).is_none_or(|end| end > HEAP_LIMIT) {
                    return None;
                }
                p.heap.add(p.heap_end, grow);
                p.heap_end += grow;
                p.heap.alloc(size)?
            }
        };
        Some((ptr, p.memory.missing_pages(ptr, rounded)))
    }).flatten()?;
    let Some(frames) = zeroed_frames(missing) else {
        free(ptr);
        return None;
    };
    // Only the program itself touches its heap, so nothing moved meanwhile.
    with_current(|p| p.memory.map_frames(ptr, rounded, frames, MapFlags::USER_RW));
    Some(ptr)
}

/// Frees one of the calling program's allocations, unmapping any pages
/// that are now entirely free. False if `ptr` isn't an allocation.
pub fn free(ptr: usize) -> bool {
    with_current(|p| {
        let Some((start, len)) = p.heap.release(ptr) else { return false };
        let (first, end) = (page_up(start), page_down(start + len));
        if end > first {
            p.memory.unmap_range(first, end, p.asid);
        }
        true
    }).unwrap_or(false)
}

/// The calling program touched `va`, which isn't mapped: if that's in the
/// stack's range, maps the stack down to there and returns true, so the
/// program can carry on.
pub fn grow_stack(va: usize) -> bool {
    if !(STACK_LIMIT..STACK_TOP).contains(&va) {
        return false;
    }
    let bottom = page_down(va);
    let Some(missing) = with_current(|p| p.memory.missing_pages(bottom, STACK_TOP - bottom)) else { return false };
    if missing == 0 {
        return false;
    }
    let Some(frames) = zeroed_frames(missing) else { return false };
    with_current(|p| p.memory.map_frames(bottom, STACK_TOP - bottom, frames, MapFlags::USER_RW));
    log::trace!("stack grew to {} KiB", (STACK_TOP - bottom) / 1024);
    true
}

/// The calling program (or the kernel, in one of its syscalls) wrote to
/// `va`, which is mapped read-only: if `fork` shared that page, gives the
/// program its own copy and returns true, so the write can be tried again.
pub fn cow_fault(va: usize) -> bool {
    with_current(|p| {
        // A page of a region that may not be written (mprotect) stays
        // read-only: the write is a fault.
        if (MMAP_BASE..MMAP_LIMIT).contains(&va) && !map_prot(&p.maps, va).is_some_and(|prot| prot & PROT_WRITE != 0) {
            return false;
        }
        p.memory.make_private(page_down(va))
    }).unwrap_or(false)
}

// ---- fork -----------------------------------------------------------------------

/// Forks the calling program, whose registers at the syscall are `frame`:
/// the child is a copy of it with one thread, the caller's, which carries
/// on from the same place with x0 = 0. It shares the parent's memory
/// copy-on-write, and its file descriptors, as on Unix; its windows,
/// other threads and pending signals aren't copied. Returns the child's
/// id.
pub fn fork(frame: &crate::scheduler::task::TrapFrame) -> Result<TaskId, &'static str> {
    let me = scheduler::current_id();
    let mut child_frame = crate::scheduler::task::TrapFrame::new_user(frame.elr as usize, frame.sp_el0 as usize, 0, 0, frame.tpidr);
    child_frame.regs = frame.regs;
    child_frame.regs[0] = 0;
    child_frame.spsr = frame.spsr;
    child_frame.fpcr = frame.fpcr;
    child_frame.fpsr = frame.fpsr;
    child_frame.q = frame.q;
    crate::arch::irq::without_irqs(|| {
        let pid = scheduler::current_pid();
        let mut table = TABLE.lock();
        let asid = table.take_asid().ok_or("too many programs are running")?;
        let Some(p) = table.processes.iter_mut().find(|p| p.task == pid && !p.exited) else {
            table.release_asid(asid);
            return Err("not a program");
        };
        let mut memory = p.memory.fork();
        // Its pages are read-only now, on every core.
        mmu::flush_asid(p.asid);
        memory.asid = asid;
        let blocked = p.threads.iter().find(|t| t.tid == me).map_or(0, |t| t.sig_blocked);
        let ttbr0 = mmu::ttbr0_value(&memory.space, asid);
        let task = scheduler::spawn_user_frame(&p.name, child_frame, ttbr0, p.uid);
        let child = Process {
            pid: 0,
            name: p.name.clone(),
            args: p.args.clone(),
            argv: p.argv.clone(),
            env: p.env.clone(),
            parent: pid,
            pgid: p.pgid,
            sid: p.sid,
            tls: p.tls,
            dl: p.dl,
            exe: p.exe.clone(),
            cwd: p.cwd.clone(),
            task,
            uid: p.uid,
            real_uid: p.real_uid,
            daemon: p.daemon,
            exited: false,
            console: p.console,
            asid,
            memory,
            heap: p.heap.clone(),
            heap_end: p.heap_end,
            maps: p.maps.clone(),
            sig_pending: 0,
            sig_handled: p.sig_handled,
            sig_ignored: p.sig_ignored,
            sig_entry: p.sig_entry,
            sig_onstack: p.sig_onstack,
            sig_abi: p.sig_abi,
            sig_counted: false,
            threads: alloc::vec![Thread::new(task, blocked)],
            windows: Vec::new(),
            http: None,
            last_error: String::new(),
            status: None,
            fds: p.fds.clone(),
            cloexec: p.cloexec,
            straced: false,
        };
        let child_pid = table.next_pid;
        table.next_pid += 1;
        table.processes.push(Process { pid: child_pid, ..child });
        Ok(task)
    })
}

// ---- exec -----------------------------------------------------------------------

/// Turns the calling program into `new` (loaded, entry point `entry`,
/// image ending at `image_end`, first thread pointer `tp`), whose
/// registers at the syscall are `frame`: it keeps its pid, parent, folder,
/// user, console and descriptors (but those marked close-on-exec are
/// closed), and blocked and ignored signals; everything else (memory,
/// other threads, handlers) is gone. Only fails before anything changed,
/// or if the program was killed meanwhile.
pub fn exec(new: NewProcess, entry: usize, image_end: usize, tp: usize, frame: &mut crate::scheduler::task::TrapFrame) -> Result<(), &'static str> {
    // Nothing else may run in the old address space once it's freed.
    if !only_thread() {
        exit_all_threads();
        EXITED.wait_until(|| only_thread() || scheduler::current_killed());
    }
    if scheduler::current_killed() {
        return Err("killed");
    }
    let heap_start = page_up(image_end);
    let NewProcess { name, args, argv, env, tls, dl, exe, memory, stdio, .. } = new;
    let mut memory = Some(memory);
    let (old, closed) = crate::arch::irq::without_irqs(|| {
        let pid = scheduler::current_pid();
        let mut table = TABLE.lock();
        let p = table.processes.iter_mut().find(|p| p.task == pid && !p.exited).ok_or("not a program")?;
        let mut memory = memory.take().unwrap();
        memory.asid = p.asid;
        let ttbr0 = mmu::ttbr0_value(&memory.space, p.asid);
        let old = core::mem::replace(&mut p.memory, memory);
        let mut closed = Vec::new();
        for n in 0..p.fds.len().min(64) {
            if p.cloexec & (1 << n) != 0 {
                closed.extend(p.fds[n].take());
            }
        }
        p.cloexec = 0;
        scheduler::replace_current_space(&name, ttbr0);
        // The old pages had the same ASID.
        mmu::flush_asid(p.asid);
        p.name = name;
        p.args = args;
        p.argv = argv;
        p.env = env;
        p.tls = tls;
        p.dl = dl;
        p.exe = exe;
        p.heap = UserHeap::new(heap_start, heap_start);
        p.heap_end = heap_start;
        p.maps.clear();
        p.sig_handled = 0;
        p.sig_entry = 0;
        p.sig_onstack = 0;
        p.sig_abi = 0;
        p.http = None;
        // POSIX timers go; alarm's stays (POSIX).
        crate::timers::forget(pid, true);
        for t in &mut p.threads {
            t.clear_tid = 0;
            t.sig_restore = None;
            t.sig_waiting = 0;
        }
        Ok((old, closed))
    })?;
    // Freed outside the lock: its pages, page tables and files.
    drop(old);
    drop(closed);
    drop(stdio);
    *frame = crate::scheduler::task::TrapFrame::new_user(entry, STACK_TOP, EXIT_STUB, 0, tp as u64);
    Ok(())
}

// ---- mmap -----------------------------------------------------------------------

/// Takes `start..end` out of `maps`, keeping the parts of regions outside
/// it, and returns the parts that were inside (start, length, prot).
fn carve(maps: &mut BTreeMap<usize, (usize, u8)>, start: usize, end: usize) -> Vec<(usize, usize, u8)> {
    let overlapping: Vec<(usize, usize, u8)> = maps.range(..end).map(|(&s, &(l, p))| (s, l, p)).filter(|&(s, l, _)| s + l > start).collect();
    let mut inside = Vec::new();
    for (s, l, prot) in overlapping {
        maps.remove(&s);
        let e = s + l;
        if s < start {
            maps.insert(s, (start - s, prot));
        }
        if e > end {
            maps.insert(end, (e - end, prot));
        }
        let (a, b) = (s.max(start), e.min(end));
        inside.push((a, b - a, prot));
    }
    inside
}

/// The prot of the region `va` is in, if it's in one.
fn map_prot(maps: &BTreeMap<usize, (usize, u8)>, va: usize) -> Option<u8> {
    maps.range(..=va).next_back().map(|(&s, &(l, p))| (s, l, p)).filter(|&(s, l, _)| va < s + l).map(|(_, _, p)| p)
}

/// How a page of a region with `prot` is mapped when it's first touched.
/// (PROT_NONE pages are never mapped that way: touching one faults.)
fn map_flags(prot: u8) -> MapFlags {
    MapFlags { writable: prot & PROT_WRITE != 0, executable: prot & PROT_EXEC != 0, ..MapFlags::USER_RW }
}

/// A mapped page's entry for a region with `prot`: a copy-on-write page
/// (`cow`) stays read-only until it's copied, even where writes are
/// allowed. PROT_EXEC alone is readable too (AArch64 user pages that can
/// run can be read).
fn prot_entry(entry: u64, prot: u8, cow: bool) -> u64 {
    mmu::entry_user_access(entry, prot != 0, prot & PROT_WRITE != 0 && !cow, prot & PROT_EXEC != 0)
}

/// Adds a region of `len` bytes with `prot` to the calling program: at
/// `addr` if `fixed` (replacing whatever was there), else at `addr` if it's
/// a hint (nonzero) and nothing is there, as on Linux (JITs ask for
/// addresses their code can encode cheaply), else wherever there's room.
/// Its pages are mapped as they're touched, zero-filled. Returns its
/// address.
pub fn mmap(addr: usize, len: usize, prot: u8, fixed: bool) -> Result<usize, &'static str> {
    if len == 0 {
        return Err("length is 0");
    }
    let len = page_up(len);
    if fixed {
        let end = addr.checked_add(len).ok_or("address out of range")?;
        if addr % PAGE_SIZE != 0 || addr < MMAP_BASE || end > MMAP_LIMIT {
            return Err("address out of range");
        }
        munmap(addr, len)?;
    }
    with_current(|p| {
        let hint_free = |maps: &BTreeMap<usize, (usize, u8)>| {
            let Some(end) = addr.checked_add(len) else { return false };
            addr != 0 && addr % PAGE_SIZE == 0 && addr >= MMAP_BASE && end <= MMAP_LIMIT
                && maps.range(..end).next_back().is_none_or(|(&s, &(l, _))| s + l <= addr)
        };
        let at = if fixed {
            addr
        } else if hint_free(&p.maps) {
            addr
        } else {
            let mut at = MMAP_BASE;
            for (&s, &(l, _)) in &p.maps {
                if s >= at + len {
                    break;
                }
                at = at.max(s + l);
            }
            if at + len > MMAP_LIMIT {
                return Err("out of address space");
            }
            at
        };
        p.maps.insert(at, (len, prot));
        Ok(at)
    }).unwrap_or(Err("not a program"))
}

/// Removes `addr..addr+len` from the calling program's regions, freeing
/// the pages in it.
pub fn munmap(addr: usize, len: usize) -> Result<(), &'static str> {
    if addr % PAGE_SIZE != 0 || len == 0 {
        return Err("bad address");
    }
    let end = addr.checked_add(page_up(len)).ok_or("bad address")?;
    if addr < MMAP_BASE || end > MMAP_LIMIT {
        return Err("address out of range");
    }
    with_current(|p| {
        carve(&mut p.maps, addr, end);
        p.memory.unmap_range(addr, end, p.asid);
    }).ok_or("not a program")
}

/// Changes the protection of `addr..addr+len`, which must all be regions.
/// Only PROT_NONE vs anything else matters: an untouched page of a
/// PROT_NONE region faults, but pages already touched stay as they are,
/// and every touched page is readable and writable.
pub fn mprotect(addr: usize, len: usize, prot: u8) -> Result<(), &'static str> {
    if addr % PAGE_SIZE != 0 {
        return Err("bad address");
    }
    let end = addr.checked_add(page_up(len)).ok_or("bad address")?;
    with_current(|p| {
        let inside = carve(&mut p.maps, addr, end);
        let covered: usize = inside.iter().map(|&(_, l, _)| l).sum();
        let ok = covered == end - addr;
        for (s, l, old) in inside {
            p.maps.insert(s, (l, if ok { prot } else { old }));
        }
        if !ok {
            return Err("not all mapped");
        }
        // Pages already touched change too.
        let pages: Vec<usize> = p.memory.pages.range(addr..end).map(|(&va, _)| va).collect();
        for va in &pages {
            if let Some(entry) = p.memory.space.page_entry(*va) {
                let cow = p.memory.cow.contains(va);
                p.memory.space.set_page_entry(*va, prot_entry(entry, prot, cow));
            }
        }
        if !pages.is_empty() {
            mmu::flush_asid(p.asid);
        }
        Ok(())
    }).unwrap_or(Err("not a program"))
}

/// Frees the pages of `addr..addr+len` that are in regions: they read as
/// zeros when touched again (madvise's MADV_DONTNEED).
pub fn mmap_discard(addr: usize, len: usize) -> Result<(), &'static str> {
    let start = page_down(addr);
    let end = addr.checked_add(len).map(page_up).ok_or("bad address")?;
    if start < MMAP_BASE || end > MMAP_LIMIT {
        return Err("address out of range");
    }
    with_current(|p| p.memory.unmap_range(start, end, p.asid)).ok_or("not a program")
}

/// Maps the pages of `va..va+len` that are in accessible regions and not
/// mapped yet. False if some page of it isn't in one (or memory ran out).
fn fault_in_maps(va: usize, len: usize) -> bool {
    let Some(end) = va.checked_add(len.max(1)) else { return false };
    if va < MMAP_BASE || end > MMAP_LIMIT {
        return false;
    }
    let (start, end) = (page_down(va), page_up(end));
    let Some(Some(missing)) = with_current(|p| {
        let mut missing = Vec::new();
        for page in (start..end).step_by(PAGE_SIZE) {
            if p.memory.page_at(page).is_some() {
                continue;
            }
            match map_prot(&p.maps, page) {
                Some(prot) if prot != 0 => missing.push((page, map_flags(prot))),
                _ => return None,
            }
        }
        Some(missing)
    }) else { return false };
    for (page, flags) in missing {
        let Some(frames) = zeroed_frames(1) else { return false };
        // Another thread may have unmapped it meanwhile: then the frame
        // goes back, and the access faults as it should.
        let mapped = with_current(|p| {
            if map_prot(&p.maps, page).is_some_and(|prot| prot != 0) {
                p.memory.map_frames(page, PAGE_SIZE, frames, flags);
                true
            } else {
                frames.into_iter().for_each(frame::free);
                false
            }
        }).unwrap_or(false);
        if !mapped {
            return false;
        }
    }
    true
}

/// The calling program touched `va`, which isn't mapped: if that's in an
/// accessible mmap region, maps the page and returns true.
pub fn mmap_fault(va: usize) -> bool {
    fault_in_maps(va, 1)
}

// ---- signals ----------------------------------------------------------------------
// A program's libc tells the kernel where its dispatcher is and which
// signals it handles or ignores. A handled signal is delivered just before
// the program next returns to user mode: its registers are saved on its
// stack (or its alternate signal stack) in a signal frame, a siginfo_t and
// a ucontext_t, and it carries on in the dispatcher with x0 = the signal,
// x1 = the siginfo_t and x2 = the ucontext_t, which calls the handler and
// then SIGNAL_RETURN with the ucontext_t to go back to where it was (or
// where the handler changed it to). A fault (a bad address, an undefined
// instruction, brk) is a signal too (`fault_signal`), delivered at once
// to the thread that faulted if it handles it; else the program ends, as
// it always did.

pub const SIGHUP: u32 = 1;
pub const SIGINT: u32 = 2;
pub const SIGQUIT: u32 = 3;
pub const SIGKILL: u32 = 9;
pub const SIGTERM: u32 = 15;
pub const SIGCHLD: u32 = 17;
pub const SIGCONT: u32 = 18;
pub const SIGSTOP: u32 = 19;
pub const SIGURG: u32 = 23;
pub const SIGWINCH: u32 = 28;
pub const NSIG: u32 = 32;
/// Signals that can't be blocked, handled or ignored.
const SIG_UNCATCHABLE: u32 = 1 << SIGKILL | 1 << SIGSTOP;
/// Signals whose default action is to do nothing.
const SIG_DEFAULT_IGNORED: u32 = 1 << SIGCHLD | 1 << SIGCONT | 1 << SIGURG | 1 << SIGWINCH;

/// Woken when a signal is sent, so interruptible waits notice.
pub static SIGNALLED: WaitQueue = WaitQueue::new();
/// How many programs have signals pending: when 0, switching to a program
/// needn't look.
static PENDING_PROGRAMS: AtomicUsize = AtomicUsize::new(0);

/// SIG_SETUP's fifth argument from a libc whose dispatcher takes a
/// SigFrame (x1 = its siginfo_t, x2 = its ucontext_t). Programs built
/// before it (statically linked, like Erlang's runtime or what tcc built)
/// pass nothing there and keep getting a LegacySigContext.
pub const SIG_ABI_UCONTEXT: u64 = 0x5543_7478; // "UCtx"

/// The signal frame before SIG_ABI_UCONTEXT: the interrupted registers,
/// with x1 pointing at it.
#[repr(C)]
#[derive(Clone, Copy)]
struct LegacySigContext {
    regs: [u64; 31],
    elr: u64,
    spsr: u64,
    sp: u64,
    fpcr: u64,
    fpsr: u64,
    blocked: u64,
    _pad: u64,
    q: [u128; 32],
}

/// What the kernel tells a handler about a signal: libc's siginfo_t.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct SigInfo {
    pub signo: i32,
    pub errno: i32,
    /// SI_USER for one a program sent; for a fault, what kind (SEGV_MAPERR...).
    pub code: i32,
    pub pid: i32,
    pub uid: u32,
    pub status: i32,
    /// For a fault: the address that faulted (the instruction, for SIGILL).
    pub addr: u64,
    pub value: u64,
}

/// libc's stack_t.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct StackT {
    pub sp: u64,
    pub flags: i32,
    _pad: i32,
    pub size: u64,
}

/// The interrupted registers, as libc's mcontext_t (Linux's field names).
#[repr(C)]
#[derive(Clone, Copy)]
pub struct MContext {
    /// For a fault, the address (FAR); else 0.
    pub fault_address: u64,
    pub regs: [u64; 31],
    pub sp: u64,
    pub pc: u64,
    pub pstate: u64,
    pub fpsr: u64,
    pub fpcr: u64,
    _pad: u64,
    pub vregs: [u128; 32],
}

/// libc's ucontext_t: what a handler gets as its third argument, and may
/// change: the program carries on from these registers (and with this
/// mask) when the handler returns (SIG_RETURN).
#[repr(C)]
#[derive(Clone, Copy)]
pub struct UContext {
    pub flags: u64,
    pub link: u64,
    pub stack: StackT,
    /// The signals blocked before the handler (restored after it).
    pub sigmask: u64,
    _pad: u64,
    pub mcontext: MContext,
}

/// What delivering a signal puts on the stack the handler runs on.
#[repr(C)]
#[derive(Clone, Copy)]
struct SigFrame {
    info: SigInfo,
    _pad: u64,
    uc: UContext,
}

const _: () = assert!(core::mem::size_of::<SigInfo>() == 40);
const _: () = assert!(core::mem::offset_of!(UContext, mcontext) == 64);
const _: () = assert!(core::mem::offset_of!(MContext, vregs) == 304);
const _: () = assert!(core::mem::offset_of!(SigFrame, uc) == 48);

// si_code for faults, as on Linux.
pub const SI_USER: i32 = 0;
pub const SI_KERNEL: i32 = 0x80;
pub const SEGV_MAPERR: i32 = 1;
pub const SEGV_ACCERR: i32 = 2;
pub const BUS_ADRALN: i32 = 1;
pub const BUS_OBJERR: i32 = 3;
pub const ILL_ILLOPC: i32 = 1;
pub const TRAP_BRKPT: i32 = 1;
pub const SIGILL: u32 = 4;
pub const SIGTRAP: u32 = 5;
pub const SIGBUS: u32 = 7;
pub const SIGFPE: u32 = 8;
pub const SIGSEGV: u32 = 11;
/// sigaltstack's flags.
const SS_ONSTACK: i32 = 1;
const SS_DISABLE: i32 = 2;

/// Keeps PENDING_PROGRAMS right after `p`'s or its threads' pending
/// masks change.
fn update_pending(p: &mut Process) {
    let any = p.sig_pending != 0 || p.threads.iter().any(|t| t.sig_pending != 0);
    if any != p.sig_counted {
        if any {
            PENDING_PROGRAMS.fetch_add(1, Ordering::AcqRel);
        } else {
            PENDING_PROGRAMS.fetch_sub(1, Ordering::AcqRel);
        }
        p.sig_counted = any;
    }
}

/// What sending `sig` to `p` does, if it isn't queued: Some(status) ends
/// the program, None does nothing. Queues it (on `thread`, or the
/// program) if the program handles it.
fn signal_action(p: &mut Process, sig: u32, thread: Option<TaskId>) -> Option<i32> {
    let bit = 1u32 << sig;
    if sig == SIGKILL || sig == SIGSTOP {
        Some(128 + sig as i32)
    } else if p.sig_ignored & bit != 0 {
        None
    } else if (p.sig_handled & bit != 0 && p.sig_entry != 0)
        || p.threads.iter().any(|t| t.sig_waiting & bit != 0)
        || (SIG_DEFAULT_IGNORED & bit == 0 && blocked_by_target(p, bit, thread))
    {
        // Handled, waited for (sigwait), or blocked: queued. A blocked
        // signal with no handler stays pending until it's unblocked, and
        // only then does its default action (apply_default_signals).
        match thread.and_then(|tid| p.threads.iter_mut().find(|t| t.tid == tid)) {
            Some(t) => t.sig_pending |= bit,
            None => p.sig_pending |= bit,
        }
        update_pending(p);
        None
    } else if SIG_DEFAULT_IGNORED & bit != 0 {
        None
    } else {
        Some(128 + sig as i32)
    }
}

/// Whether `bit` is blocked where it's going: by `thread`, or for a signal
/// to the whole program, by every thread.
fn blocked_by_target(p: &Process, bit: u32, thread: Option<TaskId>) -> bool {
    match thread.and_then(|tid| p.threads.iter().find(|t| t.tid == tid)) {
        Some(t) => t.sig_blocked & bit != 0,
        None => !p.threads.is_empty() && p.threads.iter().all(|t| t.sig_blocked & bit != 0),
    }
}

/// Takes the pending signals with no handler that are no longer blocked
/// (a mask changed), and returns the status their default action ends the
/// program with, if one does. Signals ignored by default just go.
fn take_default_signals(p: &mut Process) -> Option<i32> {
    let handled = if p.sig_entry != 0 { p.sig_handled } else { 0 };
    let waiting = p.threads.iter().fold(0, |a, t| a | t.sig_waiting);
    let unblocked_somewhere = p.threads.iter().fold(0, |a, t| a | !t.sig_blocked);
    let harmless = p.sig_ignored | SIG_DEFAULT_IGNORED;
    let mut status = None;
    let mut take = |pending: &mut u32, unblocked: u32| {
        let due = *pending & !handled & !waiting & unblocked;
        *pending &= !due;
        let fatal = due & !harmless;
        if fatal != 0 && status.is_none() {
            status = Some(128 + fatal.trailing_zeros() as i32);
        }
    };
    for t in p.threads.iter_mut() {
        take(&mut t.sig_pending, !t.sig_blocked);
    }
    take(&mut p.sig_pending, unblocked_somewhere);
    update_pending(p);
    status
}

/// After the calling thread's mask changed: does the default action of any
/// pending signal with no handler that it unblocked (ending the program,
/// for most). Called from the system calls that change masks, not from
/// signal delivery, which runs inside the scheduler.
pub fn apply_default_signals() {
    if PENDING_PROGRAMS.load(Ordering::Acquire) == 0 {
        return;
    }
    if let Some(Some(status)) = with_current(take_default_signals) {
        let id = scheduler::current_pid();
        set_status_of(id, status);
        scheduler::kill_process(id);
    }
}

/// Sends `sig` to program `id` (or with `thread`, to that one thread of
/// it) as the kernel, with no permission check: queues it if the program
/// handles it, else does the default (nothing, or ending the program with
/// status 128 + sig). 0 just checks it exists.
fn send_signal(id: TaskId, thread: Option<TaskId>, sig: u32) -> Result<(), &'static str> {
    if sig >= NSIG {
        return Err("bad signal");
    }
    let (action, tids) = {
        let mut table = TABLE.lock();
        let Some(p) = table.processes.iter_mut().find(|p| p.task == id && !p.exited) else { return Err("no such program") };
        if thread.is_some_and(|tid| !p.threads.iter().any(|t| t.tid == tid)) {
            return Err("no such thread");
        }
        if sig == 0 {
            return Ok(());
        }
        let action = signal_action(p, sig, thread);
        let tids: Vec<TaskId> = p.threads.iter().map(|t| t.tid).collect();
        (action, tids)
    };
    match action {
        Some(status) => {
            set_status_of(id, status);
            scheduler::kill_process(id);
        }
        None => {
            SIGNALLED.wake_all();
            for tid in tids {
                scheduler::wake(tid);
            }
        }
    }
    Ok(())
}

/// Sends signal `sig` to program `id` as the kernel (no permission check).
pub fn signal(id: TaskId, sig: u32) -> Result<(), &'static str> {
    send_signal(id, None, sig)
}

/// The program thread `tid` belongs to.
fn program_of_thread(tid: TaskId) -> Option<(TaskId, Uid)> {
    TABLE.lock().processes.iter().find(|p| !p.exited && p.threads.iter().any(|t| t.tid == tid)).map(|p| (p.task, p.uid))
}

/// `signal`, as the calling task: only root may signal another user's
/// programs.
pub fn signal_as_caller(id: TaskId, sig: u32) -> Result<(), &'static str> {
    let owner = TABLE.lock().processes.iter().find(|p| p.task == id && !p.exited).map(|p| p.uid);
    let Some(owner) = owner else { return Err("no such program") };
    let caller = scheduler::current_uid();
    if caller != crate::users::ROOT && caller != owner {
        return Err("that program belongs to another user");
    }
    signal(id, sig)
}

/// pthread_kill: sends `sig` to thread `tid` of the calling program.
pub fn signal_thread(tid: TaskId, sig: u32) -> Result<(), &'static str> {
    match program_of_thread(tid) {
        Some((pid, _)) if pid == scheduler::current_pid() => send_signal(pid, Some(tid), sig),
        _ => Err("no such thread"),
    }
}

/// Runs `f` on the calling program and the index of the calling thread in
/// its `threads`.
fn with_current_thread<R>(f: impl FnOnce(&mut Process, usize) -> R) -> Option<R> {
    let tid = scheduler::current_id();
    with_current(|p| {
        let i = p.threads.iter().position(|t| t.tid == tid)?;
        Some(f(p, i))
    }).flatten()
}

/// Whether the calling thread has a signal it would take now.
pub fn signal_pending() -> bool {
    PENDING_PROGRAMS.load(Ordering::Acquire) != 0
        && with_current_thread(|p, i| (p.sig_pending | p.threads[i].sig_pending) & !p.threads[i].sig_blocked != 0).unwrap_or(false)
}

/// The calling program's libc: its dispatcher, and which signals it
/// handles and ignores.
pub fn signal_setup(entry: usize, handled: u32, ignored: u32, onstack: u32, abi: u64) {
    with_current(|p| {
        p.sig_entry = entry;
        p.sig_onstack = onstack;
        p.sig_abi = if abi == SIG_ABI_UCONTEXT { abi } else { 0 };
        p.sig_handled = handled & !SIG_UNCATCHABLE;
        p.sig_ignored = ignored & !SIG_UNCATCHABLE & !p.sig_handled;
        // What's pending and now ignored goes away.
        let ignored = p.sig_ignored;
        p.sig_pending &= !ignored;
        for t in &mut p.threads {
            t.sig_pending &= !ignored;
        }
        update_pending(p);
    });
}

/// sigprocmask, for the calling thread: `how` 0 blocks `set` too, 1
/// unblocks it, 2 makes it the mask, 3 only asks. Returns the mask before.
pub fn signal_mask(how: u64, set: u32) -> Result<u32, &'static str> {
    let old = with_current_thread(|p, i| {
        let t = &mut p.threads[i];
        let old = t.sig_blocked;
        t.sig_blocked = match how {
            0 => old | set,
            1 => old & !set,
            2 => set,
            3 => old,
            _ => return Err("bad how"),
        } & !SIG_UNCATCHABLE;
        Ok(old)
    })
    .unwrap_or(Err("not a program"));
    apply_default_signals();
    old
}

/// The signals pending for the calling thread (its own and its program's).
pub fn signals_pending() -> u32 {
    with_current_thread(|p, i| p.sig_pending | p.threads[i].sig_pending).unwrap_or(0)
}

/// sigsuspend: blocks just `mask` until a signal it would take arrives,
/// then the handler runs with the mask from before (and it's back once it
/// returns).
pub fn signal_suspend(mask: u32) {
    let restore = with_current_thread(|p, i| {
        let t = &mut p.threads[i];
        let old = t.sig_blocked;
        t.sig_blocked = mask & !SIG_UNCATCHABLE;
        t.sig_restore = Some(old);
    });
    if restore.is_none() {
        return;
    }
    SIGNALLED.wait_until(|| signal_pending() || scheduler::current_killed());
    // What woke it may be a signal with no handler that `mask` unblocked.
    apply_default_signals();
}

/// sigwait: waits until a signal in `set` is pending for the calling
/// thread, takes it without running a handler, and returns it. While it
/// waits, signals in `set` are queued even if the program doesn't handle
/// them (they should be blocked, as POSIX asks). None if a signal outside
/// `set` that isn't blocked arrived first (EINTR) or the thread was killed.
pub fn signal_wait(set: u32) -> Option<u32> {
    let set = set & !SIG_UNCATCHABLE;
    let take = || {
        with_current_thread(|p, i| {
            let mine = p.threads[i].sig_pending & set;
            let sig = if mine != 0 {
                let sig = mine.trailing_zeros();
                p.threads[i].sig_pending &= !(1 << sig);
                sig
            } else if p.sig_pending & set != 0 {
                let sig = (p.sig_pending & set).trailing_zeros();
                p.sig_pending &= !(1 << sig);
                sig
            } else {
                p.threads[i].sig_waiting = set;
                return None;
            };
            p.threads[i].sig_waiting = 0;
            update_pending(p);
            Some(sig)
        })
        .flatten()
    };
    let interrupted = || signal_pending() || scheduler::current_killed();
    let ready = || {
        with_current_thread(|p, i| (p.sig_pending | p.threads[i].sig_pending) & set != 0).unwrap_or(false)
    };
    loop {
        if let Some(sig) = take() {
            return Some(sig);
        }
        SIGNALLED.wait_until(|| ready() || interrupted());
        if !ready() && interrupted() {
            with_current_thread(|p, i| p.threads[i].sig_waiting = 0);
            return None;
        }
    }
}

/// Delivers a pending signal to the current thread, whose saved registers
/// `frame` holds, about to return to user mode: saves them on its stack
/// and points it at its dispatcher. IRQs masked.
pub fn deliver_signal(frame: &mut crate::scheduler::task::TrapFrame) {
    if PENDING_PROGRAMS.load(Ordering::Acquire) == 0 || !frame.is_user() {
        return;
    }
    // Which signal, if any (taken off the pending list only once its frame
    // is on the stack).
    let Some(Some((sig, mine))) = with_current_thread(|p, i| {
        let blocked = p.threads[i].sig_blocked;
        let mine = p.threads[i].sig_pending & !blocked;
        let deliverable = mine | (p.sig_pending & !blocked);
        if deliverable == 0 || p.sig_entry == 0 {
            return None;
        }
        let sig = deliverable.trailing_zeros();
        Some((sig, mine & (1 << sig) != 0))
    }) else { return };
    let info = SigInfo { signo: sig as i32, code: SI_USER, ..Default::default() };
    if push_signal_frame(frame, sig, &info, 0) {
        with_current_thread(|p, i| {
            if mine {
                p.threads[i].sig_pending &= !(1 << sig);
            } else {
                p.sig_pending &= !(1 << sig);
            }
            update_pending(p);
        });
    }
}

/// Where the calling thread's handler for `sig` runs: just below `sp`, or
/// at the top of its alternate stack if `sig` asked for it (SA_ONSTACK)
/// and it isn't on it already. Returns where the frame goes, and the
/// stack_t that describes the alternate stack (for uc_stack).
fn signal_stack(sig: u32, sp: usize, size: usize) -> Option<(usize, StackT)> {
    with_current_thread(|p, i| {
        let (alt, alt_size) = p.threads[i].alt_stack;
        let on_alt = alt_size != 0 && sp > alt && sp <= alt + alt_size;
        let mut st = StackT { sp: alt as u64, flags: if alt_size == 0 { SS_DISABLE } else if on_alt { SS_ONSTACK } else { 0 }, _pad: 0, size: alt_size as u64 };
        let top = if alt_size != 0 && !on_alt && p.sig_onstack & (1 << sig) != 0 {
            st.flags = SS_ONSTACK;
            alt + alt_size
        } else {
            sp
        };
        (top.wrapping_sub(size) & !15, st)
    })
}

/// Makes sure `va..va+len` of the calling program is there to write the
/// signal frame to (growing the stack, or mapping mmap pages).
fn signal_frame_room(va: usize, len: usize) -> bool {
    if va >= STACK_LIMIT && va < STACK_TOP {
        let mapped = with_current(|p| p.memory.is_mapped(va, len)).unwrap_or(false);
        if !mapped && !grow_stack(va) {
            return false;
        }
    } else if (MMAP_BASE..MMAP_LIMIT).contains(&va) {
        fault_in_maps(va, len);
    }
    user_range_writable(va, len)
}

/// Starts the calling thread's handler for `sig`: saves its registers in a
/// signal frame (a siginfo_t, `info`, and a ucontext_t) on the handler's
/// stack, blocks `sig`, and carries on in libc's dispatcher with x0 = sig,
/// x1 = the siginfo_t and x2 = the ucontext_t. `fault_address` goes in the
/// ucontext's mcontext. False if the frame can't be written (the stack
/// overflowed, say), and nothing changed.
fn push_signal_frame(frame: &mut crate::scheduler::task::TrapFrame, sig: u32, info: &SigInfo, fault_address: u64) -> bool {
    if with_current(|p| p.sig_abi).unwrap_or(0) != SIG_ABI_UCONTEXT {
        return push_legacy_frame(frame, sig);
    }
    let size = core::mem::size_of::<SigFrame>();
    let Some((sp, stack)) = signal_stack(sig, frame.sp_el0 as usize, size) else { return false };
    if !signal_frame_room(sp, size) {
        return false;
    }
    with_current_thread(|p, i| {
        if p.sig_entry == 0 {
            return false;
        }
        let blocked = p.threads[i].sig_blocked;
        let restore = p.threads[i].sig_restore.take().unwrap_or(blocked);
        let sf = SigFrame {
            info: *info,
            _pad: 0,
            uc: UContext {
                flags: 0,
                link: 0,
                stack,
                sigmask: restore as u64,
                _pad: 0,
                mcontext: MContext {
                    fault_address,
                    regs: frame.regs,
                    sp: frame.sp_el0,
                    pc: frame.elr,
                    pstate: frame.spsr,
                    fpsr: frame.fpsr,
                    fpcr: frame.fpcr,
                    _pad: 0,
                    vregs: frame.q,
                },
            },
        };
        let bytes = unsafe { core::slice::from_raw_parts(&sf as *const SigFrame as *const u8, size) };
        if !p.memory.is_mapped(sp, size) || !p.memory.write(sp, bytes) {
            p.threads[i].sig_restore = Some(restore).filter(|&r| r != blocked);
            return false;
        }
        p.threads[i].sig_blocked |= 1 << sig;
        frame.regs[0] = sig as u64;
        frame.regs[1] = sp as u64;
        frame.regs[2] = (sp + core::mem::offset_of!(SigFrame, uc)) as u64;
        frame.sp_el0 = sp as u64;
        frame.elr = p.sig_entry as u64;
        true
    }).unwrap_or(false)
}

/// `push_signal_frame` for a program whose libc predates SIG_ABI_UCONTEXT:
/// the registers alone, below its stack pointer, at x1.
fn push_legacy_frame(frame: &mut crate::scheduler::task::TrapFrame, sig: u32) -> bool {
    let size = core::mem::size_of::<LegacySigContext>();
    let sp = (frame.sp_el0 as usize).wrapping_sub(size) & !15;
    if !signal_frame_room(sp, size) {
        return false;
    }
    with_current_thread(|p, i| {
        if p.sig_entry == 0 {
            return false;
        }
        let blocked = p.threads[i].sig_blocked;
        let restore = p.threads[i].sig_restore.take().unwrap_or(blocked);
        let ctx = LegacySigContext {
            regs: frame.regs,
            elr: frame.elr,
            spsr: frame.spsr,
            sp: frame.sp_el0,
            fpcr: frame.fpcr,
            fpsr: frame.fpsr,
            blocked: restore as u64,
            _pad: 0,
            q: frame.q,
        };
        let bytes = unsafe { core::slice::from_raw_parts(&ctx as *const LegacySigContext as *const u8, size) };
        if !p.memory.is_mapped(sp, size) || !p.memory.write(sp, bytes) {
            p.threads[i].sig_restore = Some(restore).filter(|&r| r != blocked);
            return false;
        }
        p.threads[i].sig_blocked |= 1 << sig;
        frame.regs[0] = sig as u64;
        frame.regs[1] = sp as u64;
        frame.sp_el0 = sp as u64;
        frame.elr = p.sig_entry as u64;
        true
    }).unwrap_or(false)
}

/// A program faulted (exception class `ec`, syndrome `esr`, fault address
/// `far`): if it handles the signal that fault means, and the faulting
/// thread doesn't block it, starts the handler and returns true. Otherwise
/// (or if the handler can't be started) false: the program is ended. The
/// handler may fix things and return (the instruction runs again), or
/// change uc_mcontext.pc to carry on elsewhere.
pub fn fault_signal(frame: &mut crate::scheduler::task::TrapFrame, ec: u64, esr: u64, far: u64) -> bool {
    let (sig, mut code, addr) = fault_kind(ec, esr, far, frame.elr);
    // Inside a mapped region (a PROT_NONE page never touched, say), it's
    // an access the protection forbids, as on Linux.
    if sig == SIGSEGV && code == SEGV_MAPERR && with_current(|p| map_prot(&p.maps, far as usize).is_some()).unwrap_or(false) {
        code = SEGV_ACCERR;
    }
    // (A program whose libc predates fault signals can't take them.)
    let handled = with_current_thread(|p, i| {
        p.sig_abi == SIG_ABI_UCONTEXT && p.sig_entry != 0 && p.sig_handled & (1 << sig) != 0 && p.threads[i].sig_blocked & (1 << sig) == 0
    }).unwrap_or(false);
    if !handled {
        set_exit_status(128 + sig as i32);
        return false;
    }
    let info = SigInfo { signo: sig as i32, code, addr, ..Default::default() };
    if push_signal_frame(frame, sig, &info, far) {
        return true;
    }
    set_exit_status(128 + sig as i32);
    false
}

/// The signal, si_code and si_addr for a fault.
fn fault_kind(ec: u64, esr: u64, far: u64, pc: u64) -> (u32, i32, u64) {
    let fsc = esr & 0x3f;
    match ec {
        // Data and instruction aborts.
        0x24 | 0x20 => match fsc {
            0x21 => (SIGBUS, BUS_ADRALN, far),
            0x04..=0x07 => (SIGSEGV, SEGV_MAPERR, far),
            0x08..=0x0f => (SIGSEGV, SEGV_ACCERR, far),
            _ => (SIGBUS, BUS_OBJERR, far),
        },
        // PC or SP misaligned.
        0x22 | 0x26 => (SIGBUS, BUS_ADRALN, if ec == 0x22 { pc } else { far }),
        // brk.
        0x3c => (SIGTRAP, TRAP_BRKPT, pc),
        // A trapped floating-point exception.
        0x2c => (SIGFPE, SI_KERNEL, pc),
        // An undefined instruction, or a system register EL0 may not use.
        _ => (SIGILL, ILL_ILLOPC, pc),
    }
}

/// SIG_RETURN: puts back the registers the ucontext at `uc` (in the
/// calling program, already checked) holds, as the handler left them, and
/// its signal mask. Only the condition flags of pstate are taken, so it
/// stays in user mode.
pub fn signal_return(frame: &mut crate::scheduler::task::TrapFrame, uc: usize) {
    if with_current(|p| p.sig_abi).unwrap_or(0) != SIG_ABI_UCONTEXT {
        let c = unsafe { (uc as *const LegacySigContext).read() };
        frame.regs = c.regs;
        frame.elr = c.elr;
        frame.spsr = (frame.spsr & !0xf000_0000) | (c.spsr & 0xf000_0000);
        frame.sp_el0 = c.sp;
        frame.fpcr = c.fpcr;
        frame.fpsr = c.fpsr;
        frame.q = c.q;
        with_current_thread(|p, i| p.threads[i].sig_blocked = c.blocked as u32 & !SIG_UNCATCHABLE);
        apply_default_signals();
        return;
    }
    let c = unsafe { (uc as *const UContext).read() };
    let m = c.mcontext;
    frame.regs = m.regs;
    frame.elr = m.pc;
    frame.spsr = (frame.spsr & !0xf000_0000) | (m.pstate & 0xf000_0000);
    frame.sp_el0 = m.sp;
    frame.fpcr = m.fpcr;
    frame.fpsr = m.fpsr;
    frame.q = m.vregs;
    with_current_thread(|p, i| p.threads[i].sig_blocked = c.sigmask as u32 & !SIG_UNCATCHABLE);
    apply_default_signals();
}

/// sigaltstack for the calling thread: `new` (if Some) becomes its
/// alternate signal stack (sp, size; size 0 or SS_DISABLE: none). Returns
/// what it had, with SS_ONSTACK if `sp` (the thread's) is on it. Fails if
/// it's on it (it can't be changed then) or the new one is too small.
pub fn sigaltstack(new: Option<StackT>, sp: usize) -> Result<StackT, &'static str> {
    with_current_thread(|p, i| {
        let (alt, size) = p.threads[i].alt_stack;
        let on = size != 0 && sp > alt && sp <= alt + size;
        let old = StackT { sp: alt as u64, flags: if size == 0 { SS_DISABLE } else if on { SS_ONSTACK } else { 0 }, _pad: 0, size: size as u64 };
        if let Some(n) = new {
            if on {
                return Err("on the alternate stack");
            }
            if n.flags & SS_DISABLE != 0 {
                p.threads[i].alt_stack = (0, 0);
            } else {
                if (n.size as usize) < SIG_STACK_MIN {
                    return Err("stack too small");
                }
                p.threads[i].alt_stack = (n.sp as usize, n.size as usize);
            }
        }
        Ok(old)
    }).ok_or("not a program")?
}

/// The smallest alternate signal stack (MINSIGSTKSZ): room for a frame.
pub const SIG_STACK_MIN: usize = 2048;

/// The most SIG_RETURN reads (either frame's registers).
pub const SIG_CONTEXT_SIZE: usize = if core::mem::size_of::<UContext>() > core::mem::size_of::<LegacySigContext>() { core::mem::size_of::<UContext>() } else { core::mem::size_of::<LegacySigContext>() };

// ---- threads ----------------------------------------------------------------------

/// Starts another thread of the calling program: `entry(arg)` on the
/// stack `sp`, with TPIDR_EL0 = `tp`. When it ends, 0 is written to the
/// u32 at `clear_tid` (if not 0) and futex waiters there are woken.
/// Returns its id.
pub fn thread_create(entry: usize, sp: usize, arg: u64, tp: u64, clear_tid: usize) -> Result<TaskId, &'static str> {
    let me = scheduler::current_id();
    crate::arch::irq::without_irqs(|| {
        let pid = scheduler::current_pid();
        let mut table = TABLE.lock();
        let p = table.processes.iter_mut().find(|p| p.task == pid && !p.exited).ok_or("not a program")?;
        if p.threads.len() >= MAX_THREADS {
            return Err("too many threads");
        }
        // It starts with its creator's signal mask, as on Unix.
        let blocked = p.threads.iter().find(|t| t.tid == me).map_or(0, |t| t.sig_blocked);
        let ttbr0 = mmu::ttbr0_value(&p.memory.space, p.asid);
        let name = alloc::format!("{}:{}", p.name, p.threads.len() + 1);
        let tid = scheduler::spawn_thread(&name, entry, sp, arg, tp, ttbr0, p.uid, pid);
        let mut t = Thread::new(tid, blocked);
        t.clear_tid = clear_tid;
        p.threads.push(t);
        Ok(tid)
    })
}

/// The calling thread is ending (THREAD_EXIT): clears and wakes its
/// `clear_tid`. If it's the program's last thread, the program exits
/// with status 0 (unless it already has one).
pub fn thread_exiting() {
    let Some(clear_tid) = with_current_thread(|p, i| core::mem::take(&mut p.threads[i].clear_tid)) else { return };
    if clear_tid != 0 && clear_tid % 4 == 0 && user_range_ok(clear_tid, 4) {
        unsafe { (clear_tid as *mut u32).write_volatile(0) };
        futex_wake(clear_tid, u32::MAX);
    }
    let last = with_current(|p| p.threads.len() == 1).unwrap_or(false);
    if last {
        set_exit_status(0);
    }
}

/// The whole calling program is ending (exit, or a fault): its other
/// threads are stopped too.
pub fn exit_all_threads() {
    let me = scheduler::current_id();
    let others: Vec<TaskId> = with_current(|p| p.threads.iter().map(|t| t.tid).filter(|&t| t != me).collect()).unwrap_or_default();
    for tid in others {
        scheduler::kill(tid);
    }
}

/// Whether the calling thread is its program's only one.
pub fn only_thread() -> bool {
    with_current(|p| p.threads.len() <= 1).unwrap_or(true)
}

// ---- futexes ---------------------------------------------------------------------
// A thread waits on a u32 in its program's memory until another wakes it:
// what pthread mutexes, condition variables and joins are built on. Keyed
// by (program, address).

struct FutexWaiter {
    pid: TaskId,
    addr: usize,
    tid: TaskId,
    woken: bool,
}

static FUTEX_WAITERS: IrqMutex<Vec<FutexWaiter>> = IrqMutex::new(Vec::new());
static FUTEX_QUEUE: WaitQueue = WaitQueue::new();

/// How a futex wait ended.
pub enum FutexWait {
    Woken,
    TimedOut,
    Signalled,
    /// The u32 wasn't `expected`, so it didn't wait.
    Changed,
}

/// Waits on the calling program's u32 at `addr` (aligned, already checked
/// with `user_range_ok`, so mapped) if it still holds `expected`, until
/// `futex_wake`, the deadline, a signal, or being killed.
pub fn futex_wait(addr: usize, expected: u32, deadline: Option<u64>) -> FutexWait {
    let pid = scheduler::current_pid();
    let tid = scheduler::current_id();
    {
        let mut waiters = FUTEX_WAITERS.lock();
        // Checked under the lock, so a wake after the change can't be missed.
        let now = unsafe { (addr as *const u32).read_volatile() };
        if now != expected {
            return FutexWait::Changed;
        }
        waiters.push(FutexWaiter { pid, addr, tid, woken: false });
    }
    let woken = || FUTEX_WAITERS.lock().iter().any(|w| w.tid == tid && w.woken);
    FUTEX_QUEUE.wait_until_deadline(deadline, || woken() || signal_pending() || scheduler::current_killed());
    let was_woken = {
        let mut waiters = FUTEX_WAITERS.lock();
        let i = waiters.iter().position(|w| w.tid == tid);
        i.map(|i| waiters.swap_remove(i).woken).unwrap_or(false)
    };
    if was_woken {
        FutexWait::Woken
    } else if signal_pending() {
        FutexWait::Signalled
    } else {
        FutexWait::TimedOut
    }
}

/// Wakes up to `n` of the calling program's threads waiting on `addr`.
/// Returns how many.
pub fn futex_wake(addr: usize, n: u32) -> u32 {
    let pid = scheduler::current_pid();
    let mut tids = Vec::new();
    {
        let mut waiters = FUTEX_WAITERS.lock();
        for w in waiters.iter_mut().filter(|w| w.pid == pid && w.addr == addr && !w.woken) {
            if tids.len() as u32 >= n {
                break;
            }
            w.woken = true;
            tids.push(w.tid);
        }
    }
    for &tid in &tids {
        scheduler::wake(tid);
    }
    tids.len() as u32
}

/// Drops whatever a reaped program left waiting.
fn futex_forget(pid: TaskId) {
    FUTEX_WAITERS.lock().retain(|w| w.pid != pid);
}

/// The calling program's (free, total) heap bytes, counting the memory its
/// heap could still grow into.
pub fn heap_stats() -> Option<(usize, usize)> {
    let growable = frame::stats().0 * PAGE_SIZE;
    with_current(|p| (p.heap.total - p.heap.in_use + growable, p.heap.total + growable))
}

/// How the calling program is connected to the console; None if the
/// caller isn't a program.
pub fn console() -> Option<Console> {
    with_current(|p| p.console)
}

/// The calling program's command-line arguments.
pub fn args() -> Option<String> {
    with_current(|p| p.args.clone())
}

/// The calling program's current folder, or None if it isn't a program.
/// The calling program's argv block (see `Process::argv`).
pub fn argv() -> Option<Vec<u8>> {
    with_current(|p| p.argv.clone())
}

/// Program `id`'s argv block, if it's running.
pub fn argv_of(id: TaskId) -> Option<Vec<u8>> {
    TABLE.lock().processes.iter().find(|p| p.task == id && !p.exited).map(|p| p.argv.clone())
}

/// The calling program's environment block (see `Process::env`).
pub fn env() -> Option<Vec<u8>> {
    with_current(|p| p.env.clone())
}

/// The calling program's TLS image.
pub fn tls_image() -> Option<crate::loader::elf::TlsImage> {
    with_current(|p| p.tls)
}

/// Replaces the calling program's TLS image: its dynamic linker does,
/// once it knows its libraries' TLS too. Threads created from now on copy
/// it; the linker gives the first thread a new block itself.
pub fn set_tls_image(tls: crate::loader::elf::TlsImage) -> Result<(), &'static str> {
    if !tls.align.is_power_of_two() || tls.filesz > tls.memsz || tls.tp_offset() < 16 {
        return Err("bad TLS image");
    }
    with_current(|p| p.tls = tls).ok_or("not a program")
}

/// The file the calling program was loaded from.
pub fn exe_path() -> Option<String> {
    with_current(|p| p.exe.clone())
}

/// What the calling program's interpreter needs to know (see `DlInfo`).
pub fn dl_info() -> Option<crate::loader::elf::DlInfo> {
    with_current(|p| p.dl)
}

/// The program that started the calling one, or 0.
pub fn parent() -> Option<TaskId> {
    with_current(|p| p.parent)
}

pub fn cwd() -> Option<String> {
    with_current(|p| p.cwd.clone())
}

/// Changes the calling program's current folder to `path` (absolute, and
/// already checked to be a folder). Returns whether it's a program.
pub fn set_cwd(path: String) -> bool {
    with_current(|p| p.cwd = path).is_some()
}

/// How big the calling program's allocation at `ptr` is (rounded up to 16
/// bytes), or None if that isn't one.
pub fn alloc_size(ptr: usize) -> Option<usize> {
    with_current(|p| p.heap.used.get(&ptr).copied()).flatten()
}

/// Whether task `id` is a program that hasn't ended.
pub fn is_running(id: TaskId) -> bool {
    TABLE.lock().processes.iter().any(|p| p.task == id && !p.exited)
}

pub fn is_straced(id: TaskId) -> bool {
    if !cfg!(feature = "stracing_enabled") { return false; }
    TABLE.lock().processes.iter().any(|p| p.task == id && !p.exited && p.straced)
}

pub fn toggle_straced(id: TaskId) {
    log::debug!("toggled process {}'s strace", id);
    TABLE.lock().processes.iter_mut().find(|p| p.task == id && !p.exited).map(|p| p.straced = !p.straced);
}

/// Program `id`'s exit status, once it has ended and been reaped: None
/// while it's still around, Some(None) if there's no such program (or it
/// ended too long ago to remember).
/// Up to `len` bytes (at most 256) of program `pid`'s memory at `va`, as
/// text: for debugging (a hung syscall's path argument).
pub fn peek_string(pid: TaskId, va: usize, len: usize) -> Option<String> {
    let mut buf = alloc::vec![0u8; len.min(256)];
    let table = TABLE.lock();
    let p = table.processes.iter().find(|p| p.task == pid && !p.exited)?;
    p.memory.read(va, &mut buf).then(|| String::from_utf8_lossy(&buf).into_owned())
}

pub fn exit_status(id: TaskId) -> Option<Option<i32>> {
    let table = TABLE.lock();
    if table.processes.iter().any(|p| p.task == id) || table.reaping.contains(&id) {
        return None;
    }
    Some(table.statuses.iter().rev().find(|(t, _)| *t == id).map(|&(_, s)| s))
}

/// Records the calling program's exit status (kept as 0-255), unless it
/// already has one.
pub fn set_exit_status(status: i32) {
    with_current(|p| { p.status.get_or_insert(status & 0xff); });
}

fn set_status_of(id: TaskId, status: i32) {
    if let Some(p) = TABLE.lock().processes.iter_mut().find(|p| p.task == id && !p.exited) {
        p.status.get_or_insert(status);
    }
}

// ---- file descriptors --------------------------------------------------------
// These hand back any descriptor they replace or remove, for the caller to
// drop once the table's lock is released: closing a file can wait for the
// disk.

/// The calling program's descriptor `fd`.
pub fn fd_get(fd: u64) -> Option<Fd> {
    with_current(|p| p.fds.get(fd as usize).cloned().flatten()).flatten()
}

/// Gives `object` the calling program's lowest free descriptor number.
pub fn fd_add(object: Fd) -> Result<u64, Fd> {
    let mut object = Some(object);
    let added = with_current(|p| {
        let n = match p.fds.iter().position(Option::is_none) {
            Some(n) => n,
            None if p.fds.len() < MAX_FDS => { p.fds.push(None); p.fds.len() - 1 }
            None => return None,
        };
        p.fds[n] = object.take();
        p.cloexec &= !(1u64 << n);
        Some(n as u64)
    }).flatten();
    added.ok_or_else(|| object.take().unwrap())
}

/// Closes descriptor `fd`; None if it wasn't open.
pub fn fd_take(fd: u64) -> Option<Fd> {
    with_current(|p| {
        if fd < 64 {
            p.cloexec &= !(1u64 << fd);
        }
        p.fds.get_mut(fd as usize).and_then(Option::take)
    }).flatten()
}

/// Marks the calling program's descriptor `fd` close-on-exec, or not.
/// False if it isn't open.
pub fn fd_set_cloexec(fd: u64, on: bool) -> bool {
    with_current(|p| {
        if p.fds.get(fd as usize).is_none_or(Option::is_none) {
            return false;
        }
        if on { p.cloexec |= 1 << fd } else { p.cloexec &= !(1 << fd) }
        true
    }).unwrap_or(false)
}

/// Whether descriptor `fd` is close-on-exec; None if it isn't open.
pub fn fd_cloexec(fd: u64) -> Option<bool> {
    with_current(|p| p.fds.get(fd as usize).cloned().flatten().map(|_| p.cloexec & (1 << fd) != 0)).flatten()
}

/// Makes descriptor `to` refer to `object`, giving back what it was.
/// Err if `to` is out of range.
pub fn fd_set(to: u64, object: Fd) -> Result<Option<Fd>, Fd> {
    let to = to as usize;
    if to >= MAX_FDS {
        return Err(object);
    }
    let mut object = Some(object);
    let old = with_current(|p| {
        if p.fds.len() <= to {
            p.fds.resize(to + 1, None);
        }
        p.cloexec &= !(1u64 << to);
        core::mem::replace(&mut p.fds[to], object.take())
    });
    old.ok_or_else(|| object.take().unwrap())
}

/// Closes every descriptor of the calling program (it's exiting).
pub fn fd_take_all() -> Vec<Fd> {
    with_current(|p| core::mem::take(&mut p.fds).into_iter().flatten().collect()).unwrap_or_default()
}

/// Keeps `reply` for the calling program (replacing the last one).
pub fn set_http(reply: Option<HttpReply>) {
    with_current(|p| p.http = reply);
}

/// Runs `f` on the calling program's last HTTP response.
pub fn with_http<R>(f: impl FnOnce(Option<&HttpReply>) -> R) -> Option<R> {
    with_current(|p| f(p.http.as_ref()))
}

/// Records why the calling program's last call failed.
pub fn set_error(why: &str) {
    with_current(|p| p.last_error = String::from(why));
}

pub fn last_error() -> Option<String> {
    with_current(|p| p.last_error.clone())
}

/// Records that the calling program opened window `id`, so it's closed
/// when the program ends.
pub fn add_window(id: WindowId, kind: WindowKind) {
    with_current(|p| p.windows.push((id, kind)));
}

/// Whether the caller may use window `id`: kernel code may use any, a
/// program only its own.
pub fn owns_window(id: WindowId, kind: WindowKind) -> bool {
    with_current(|p| p.windows.contains(&(id, kind))).unwrap_or(true)
}

/// Forgets a window the calling program closed itself.
pub fn remove_window(id: WindowId) {
    with_current(|p| p.windows.retain(|&(w, _)| w != id));
}

// ---- process groups and sessions ----------------------------------------------
// As on Unix: a program starts in its starter's group and session (the
// shell and desktop start each program in new ones of its own). Groups
// and sessions are named by their first program's id.

/// Program `id`'s (id, process group, session), if it's running.
pub fn ids(id: TaskId) -> Option<(TaskId, TaskId, TaskId)> {
    TABLE.lock().processes.iter().find(|p| p.task == id && !p.exited).map(|p| (p.task, p.pgid, p.sid))
}

/// The calling program's (id, process group, session).
pub fn my_ids() -> Option<(TaskId, TaskId, TaskId)> {
    ids(scheduler::current_pid())
}

/// setpgid: moves program `id` (0: the caller), which must be the caller
/// or one of its children, into group `pgid` (0: a new one named after
/// it), which must be in the caller's session.
pub fn set_pgid(id: TaskId, pgid: TaskId) -> Result<(), &'static str> {
    let me = scheduler::current_pid();
    let mut table = TABLE.lock();
    let Some(my_sid) = table.processes.iter().find(|p| p.task == me && !p.exited).map(|p| p.sid) else { return Err("not a program") };
    let id = if id == 0 { me } else { id };
    let pgid = if pgid == 0 { id } else { pgid };
    let group_exists = table.processes.iter().any(|p| p.pgid == pgid && p.sid == my_sid && !p.exited);
    let Some(target) = table.processes.iter_mut().find(|p| p.task == id && !p.exited) else { return Err("no such program") };
    if id != me && target.parent != me {
        return Err("no such program among the caller's children");
    }
    if target.sid != my_sid {
        return Err("not permitted: that program is in another session");
    }
    if target.sid == id {
        return Err("not permitted: a session's leader can't change its group");
    }
    if pgid != id && !group_exists {
        return Err("not permitted: no such process group in the session");
    }
    target.pgid = pgid;
    Ok(())
}

/// setsid: makes the caller the leader of a new session and a new group,
/// without a controlling terminal. Not for a group's leader.
pub fn set_sid() -> Result<TaskId, &'static str> {
    let me = scheduler::current_pid();
    let mut table = TABLE.lock();
    if table.processes.iter().any(|p| p.pgid == me && p.task != me && !p.exited)
        || table.processes.iter().any(|p| p.task == me && p.pgid == me) {
        return Err("not permitted: the caller already leads a process group");
    }
    let p = table.processes.iter_mut().find(|p| p.task == me && !p.exited).ok_or("not a program")?;
    p.pgid = me;
    p.sid = me;
    Ok(me)
}

/// Sends `sig` to every program in group `pgid`. As the caller (`checked`),
/// only to the ones it may signal; fails if there were none.
pub fn signal_group(pgid: TaskId, sig: u32, checked: bool) -> Result<(), &'static str> {
    let caller = scheduler::current_uid();
    let members: Vec<(TaskId, Uid)> = TABLE.lock().processes.iter().filter(|p| p.pgid == pgid && !p.exited).map(|p| (p.task, p.uid)).collect();
    if members.is_empty() {
        return Err("no such program in that process group");
    }
    let allowed: Vec<TaskId> = members.iter().filter(|&&(_, uid)| !checked || caller == crate::users::ROOT || caller == uid).map(|&(id, _)| id).collect();
    if allowed.is_empty() {
        return Err("that process group belongs to another user");
    }
    for id in allowed {
        let _ = signal(id, sig);
    }
    Ok(())
}

/// Whether any program is still in session `sid`.
pub fn session_alive(sid: TaskId) -> bool {
    TABLE.lock().processes.iter().any(|p| p.sid == sid && !p.exited)
}

/// Whether group `pgid` has a program in session `sid`.
pub fn group_in_session(pgid: TaskId, sid: TaskId) -> bool {
    TABLE.lock().processes.iter().any(|p| p.pgid == pgid && p.sid == sid && !p.exited)
}

/// Sends `sig` to every program in session `sid` (a terminal hung up).
pub fn signal_session(sid: TaskId, sig: u32) {
    let members: Vec<TaskId> = TABLE.lock().processes.iter().filter(|p| p.sid == sid && !p.exited).map(|p| p.task).collect();
    for id in members {
        let _ = signal(id, sig);
    }
}

/// Ctrl+C: kills the programs started with `run` (several, for a
/// pipeline), if any are going. Returns whether there were any. Safe from
/// IRQ context (it doesn't allocate).
pub fn interrupt_foreground() -> bool {
    let mut ids = [0 as TaskId; 16];
    let mut count = 0;
    let mut handled = [0 as TaskId; 16];
    let mut n_handled = 0;
    for p in TABLE.lock().processes.iter_mut().filter(|p| p.console == Console::Foreground && !p.exited) {
        if p.sig_handled & (1 << SIGINT) != 0 && p.sig_entry != 0 {
            if n_handled < handled.len() {
                handled[n_handled] = p.task;
                n_handled += 1;
            }
            continue;
        }
        if count < ids.len() {
            p.status.get_or_insert(STATUS_INTERRUPTED);
            ids[count] = p.task;
            count += 1;
        }
    }
    if count > 0 {
        INTERRUPTED.store(true, Ordering::Release);
    }
    for &id in &ids[..count] {
        scheduler::kill_process(id);
    }
    for &id in &handled[..n_handled] {
        let _ = signal(id, SIGINT);
    }
    count + n_handled > 0
}

/// Sends `sig` to the console's foreground programs that handle it (the
/// Terminal window was resized: SIGWINCH).
pub fn signal_foreground(sig: u32) {
    let mut ids = [0 as TaskId; 16];
    let mut count = 0;
    for p in TABLE.lock().processes.iter().filter(|p| p.console == Console::Foreground && !p.exited) {
        if p.sig_handled & (1 << sig) != 0 && p.sig_entry != 0 && count < ids.len() {
            ids[count] = p.task;
            count += 1;
        }
    }
    for &id in &ids[..count] {
        let _ = signal(id, sig);
    }
}

/// Whether the last foreground program was ended by Ctrl+C (and forgets it).
pub fn take_interrupted() -> bool {
    INTERRUPTED.swap(false, Ordering::AcqRel)
}

/// Whether a program started with `run` is still going, or hasn't been
/// reaped yet (so its files may not be written back).
pub fn foreground_running() -> bool {
    TABLE.lock().processes.iter().any(|p| p.console == Console::Foreground)
}

/// A running program, for `ps` and the Task Manager.
pub struct ProcessInfo {
    pub pid: Pid,
    pub task: TaskId,
    /// Who it acts as.
    pub uid: Uid,
    pub console: Console,
    pub heap_used: usize,
    /// All the memory mapped for it: image, heap and stack.
    pub memory: usize,
    pub windows: usize,
}

pub fn list() -> Vec<ProcessInfo> {
    TABLE.lock().processes.iter()
        .filter(|p| !p.exited)
        .map(|p| ProcessInfo {
            pid: p.pid,
            task: p.task,
            uid: p.uid,
            console: p.console,
            heap_used: p.heap.in_use,
            memory: p.memory.pages.len() * PAGE_SIZE,
            windows: p.windows.len(),
        })
        .collect()
}

/// Ends program `id`. Kernel tasks can't be killed, and only root can
/// end another user's programs.
pub fn kill(id: TaskId) -> Result<(), &'static str> {
    let owner = TABLE.lock().processes.iter().find(|p| p.task == id && !p.exited).map(|p| p.uid);
    let Some(owner) = owner else {
        return Err(if scheduler::tasks().iter().any(|t| t.id == id) { "that's a kernel task, not a program" } else { "no such task" });
    };
    let caller = scheduler::current_uid();
    if caller != crate::users::ROOT && caller != owner {
        return Err("that program belongs to another user");
    }
    set_status_of(id, STATUS_KILLED);
    scheduler::kill_process(id);
    Ok(())
}

/// Whether the calling program is a daemon (see `Process::daemon`).
pub fn is_daemon() -> bool {
    with_current(|p| p.daemon).unwrap_or(false)
}

/// Makes the calling program act as `uid` from now on, if root started
/// it (sshd does, for whoever logs in, and goes back to root after).
pub fn set_uid(uid: Uid) -> Result<(), &'static str> {
    with_current(|p| {
        if p.real_uid != crate::users::ROOT {
            return Err("only programs root started can change who they act as");
        }
        p.uid = uid;
        Ok(())
    }).unwrap_or(Err("not a program"))?;
    scheduler::set_process_uid(scheduler::current_pid(), uid);
    Ok(())
}

/// Ends every program, whoever started it (logging out), except daemons.
pub fn kill_all() {
    let tasks: Vec<TaskId> = TABLE.lock().processes.iter().filter(|p| !p.exited && !p.daemon).map(|p| p.task).collect();
    for id in tasks {
        set_status_of(id, STATUS_KILLED);
        scheduler::kill_process(id);
    }
}

/// Whether all of `ptr..ptr+len` is mapped in the calling program's
/// address space (growing the stack first if it's on the stack). During
/// its syscalls TTBR0 holds that address space, so the kernel can then
/// read and write such a range directly. (Every page a program has is
/// writable.)
pub fn user_range_ok(ptr: usize, len: usize) -> bool {
    let len = len.max(1);
    let Some(end) = ptr.checked_add(len) else { return false };
    let mapped = || with_current(|p| p.memory.is_mapped(ptr, len)).unwrap_or(false);
    // A buffer on the stack, below where the program has touched yet.
    let there = mapped() || (ptr >= STACK_LIMIT && end <= STACK_TOP && grow_stack(ptr) && mapped())
        || (ptr >= MMAP_BASE && end <= MMAP_LIMIT && fault_in_maps(ptr, len) && mapped());
    // ...and the program may read it (not PROT_NONE).
    there && user_range_has(ptr, end, |prot| prot != 0)
}

/// `user_range_ok`, for memory the kernel writes into: the program may
/// write it too (not mprotect'd read-only). Copy-on-write pages count:
/// the kernel's write copies them.
pub fn user_range_writable(ptr: usize, len: usize) -> bool {
    let len = len.max(1);
    user_range_ok(ptr, len) && user_range_has(ptr, ptr + len, |prot| prot & PROT_WRITE != 0)
}

/// Whether every page of `start..end` in the mmap area has a protection
/// `ok` accepts (other memory, the image, heap and stack, always does).
fn user_range_has(start: usize, end: usize, ok: impl Fn(u8) -> bool) -> bool {
    if end <= MMAP_BASE || start >= MMAP_LIMIT {
        return true;
    }
    with_current(|p| {
        (page_down(start.max(MMAP_BASE))..end.min(MMAP_LIMIT)).step_by(PAGE_SIZE).all(|va| map_prot(&p.maps, va).is_some_and(&ok))
    }).unwrap_or(true)
}

/// Sends SIGTERM and then SIGKILL
/// to all processes
pub fn shutdown_programs() {
    use crate::scheduler::{current_pid, wait::sleep_ms};
    let me = current_pid();
    log::debug!("shutting down {} programs", list().len());
    for p in list() {
        if p.task != me { let _ = signal(p.task, SIGTERM); }
    }
    sleep_ms(2500);
    for p in list() {
        if p.task != me { let _ = signal(p.task, SIGKILL); }
    }
}

#[cfg(feature = "test")]
pub mod tests {
    use super::*;

    const START: usize = USER_BASE + 0x10000;

    fn test_heap_alloc_is_aligned_and_in_range() {
        let mut heap = UserHeap::new(START, START + 0x10000);
        for size in [1, 15, 16, 17, 100, 4096] {
            let p = heap.alloc(size).unwrap();
            assert!(p % 16 == 0 && p >= START && p + size <= START + 0x10000);
        }
    }

    fn test_heap_allocations_dont_overlap() {
        let mut heap = UserHeap::new(START, START + 0x10000);
        let a = heap.alloc(100).unwrap();
        let b = heap.alloc(100).unwrap();
        assert!(b >= a + 100 || a >= b + 100);
    }

    fn test_heap_runs_out_and_recovers() {
        let mut heap = UserHeap::new(START, START + 1024);
        let a = heap.alloc(1024).unwrap();
        assert!(heap.alloc(16).is_none());
        assert!(heap.free(a));
        assert_eq!(heap.alloc(1024), Some(a));
    }

    fn test_heap_free_merges_neighbours() {
        let mut heap = UserHeap::new(START, START + 3 * 256);
        let a = heap.alloc(256).unwrap();
        let b = heap.alloc(256).unwrap();
        let c = heap.alloc(256).unwrap();
        // Freed out of order, the three must merge back into one range.
        assert!(heap.free(a) && heap.free(c) && heap.free(b));
        assert_eq!(heap.free.len(), 1);
        assert_eq!(heap.in_use, 0);
        assert_eq!(heap.alloc(3 * 256), Some(START));
    }

    fn test_heap_rejects_bad_frees() {
        let mut heap = UserHeap::new(START, START + 1024);
        let a = heap.alloc(64).unwrap();
        assert!(!heap.free(a + 16), "freeing inside an allocation");
        assert!(!heap.free(0x1234));
        assert!(heap.free(a));
        assert!(!heap.free(a), "double free");
    }

    fn test_heap_huge_request_fails() {
        let mut heap = UserHeap::new(START, START + 1024);
        assert!(heap.alloc(usize::MAX).is_none());
        assert!(heap.alloc(usize::MAX - 8).is_none());
    }

    fn test_heap_grows_into_added_memory() {
        let mut heap = UserHeap::new(START, START + 256);
        let a = heap.alloc(128).unwrap();
        assert!(heap.alloc(256).is_none());
        assert_eq!(heap.free_at_end(START + 256), 128);
        // Growing merges the new memory with the free range at the end.
        heap.add(START + 256, 256);
        assert_eq!(heap.free_at_end(START + 512), 384);
        assert_eq!(heap.alloc(384), Some(a + 128));
    }

    fn test_memory_maps_zeroed_pages() {
        let mut mem = Memory::new();
        assert!(mem.map_range(START + 100, 2 * PAGE_SIZE, MapFlags::USER_RW));
        // 100 bytes in, two pages long: that touches three pages.
        assert_eq!(mem.pages.len(), 3);
        assert!(mem.is_mapped(START, 3 * PAGE_SIZE));
        assert!(!mem.is_mapped(START, 3 * PAGE_SIZE + 1));
        assert!(!mem.is_mapped(START - 1, 2));
        let pa = mem.page_at(START + PAGE_SIZE).unwrap();
        assert!(unsafe { core::slice::from_raw_parts(phys_to_virt(pa) as *const u8, PAGE_SIZE) }.iter().all(|&b| b == 0));
        // Mapping again maps nothing new.
        assert!(mem.map_range(START, PAGE_SIZE, MapFlags::USER_RW));
        assert_eq!(mem.pages.len(), 3);
    }

    fn test_memory_writes_across_pages() {
        let mut mem = Memory::new();
        assert!(mem.map_range(START, 2 * PAGE_SIZE, MapFlags::USER_RW));
        let bytes: Vec<u8> = (0..64).collect();
        assert!(mem.write(START + PAGE_SIZE - 32, &bytes));
        let first = mem.page_at(START).unwrap();
        let second = mem.page_at(START + PAGE_SIZE).unwrap();
        let tail = unsafe { core::slice::from_raw_parts((phys_to_virt(first) + PAGE_SIZE - 32) as *const u8, 32) };
        let head = unsafe { core::slice::from_raw_parts(phys_to_virt(second) as *const u8, 32) };
        assert_eq!(tail, &bytes[..32]);
        assert_eq!(head, &bytes[32..]);
        assert!(!mem.write(START + 2 * PAGE_SIZE - 8, &bytes), "running off the mapped pages");
    }

    fn test_memory_gives_its_frames_back() {
        let (free_before, _) = frame::stats();
        {
            let mut mem = Memory::new();
            assert!(mem.map_range(START, 64 * PAGE_SIZE, MapFlags::USER_RW));
            assert!(frame::stats().0 < free_before - 64);
        }
        assert_eq!(frame::stats().0, free_before, "pages or page tables leaked");
    }

    fn test_new_process_has_stack_and_exit_stub() {
        let (free_before, _) = frame::stats();
        {
            let new = NewProcess::new("test", Console::Detached, crate::users::ROOT).unwrap();
            assert!(new.memory.is_mapped(STACK_TOP - STACK_INITIAL, STACK_INITIAL));
            assert!(!new.memory.is_mapped(STACK_TOP - STACK_INITIAL - PAGE_SIZE, 1), "more stack than it starts with");
            let stub = new.memory.page_at(EXIT_STUB).unwrap();
            assert_eq!(unsafe { *(phys_to_virt(stub) as *const [u32; 2]) }, EXIT_CODE);
            assert!(!new.memory.is_mapped(USER_BASE, 1), "nothing loaded yet");
        }
        assert_eq!(frame::stats().0, free_before);
    }

    fn test_forked_memory_is_copied_on_write() {
        let (free_before, _) = frame::stats();
        {
            let mut parent = Memory::new();
            assert!(parent.map_range(START, 4 * PAGE_SIZE, MapFlags::USER_RW));
            assert!(parent.write(START, b"parent"));
            let mut child = parent.fork();
            assert_eq!(child.pages, parent.pages, "the frames are shared");
            assert_eq!(child.cow.len(), 4);
            assert!(!mmu::entry_writable(parent.space.page_entry(START).unwrap()), "shared pages are read-only");
            // The child writes: it gets its own copy, holding what was there.
            assert!(child.write(START + 2, b"ild"));
            assert_ne!(child.page_at(START), parent.page_at(START));
            let mut buf = [0u8; 6];
            assert!(child.read(START, &mut buf) && &buf == b"paildt");
            assert!(parent.read(START, &mut buf) && &buf == b"parent");
            assert!(mmu::entry_writable(child.space.page_entry(START).unwrap()));
            // The parent's page is its alone now: no copy, just writable again.
            let before = parent.page_at(START);
            assert!(parent.make_private(START));
            assert_eq!(parent.page_at(START), before);
            // A grandchild shares what's still shared three ways.
            let grandchild = child.fork();
            assert_eq!(SHARED.lock().get(&parent.page_at(START + PAGE_SIZE).unwrap()), Some(&3));
            drop(grandchild);
            child.unmap_range(START + PAGE_SIZE, START + 2 * PAGE_SIZE, 0);
            assert!(SHARED.lock().get(&parent.page_at(START + PAGE_SIZE).unwrap()).is_none());
        }
        assert_eq!(frame::stats().0, free_before, "shared frames leaked");
    }

    pub fn run() {
        crate::test::run_all(&[
            &test_heap_alloc_is_aligned_and_in_range,
            &test_heap_allocations_dont_overlap,
            &test_heap_runs_out_and_recovers,
            &test_heap_free_merges_neighbours,
            &test_heap_rejects_bad_frees,
            &test_heap_huge_request_fails,
            &test_heap_grows_into_added_memory,
            &test_memory_maps_zeroed_pages,
            &test_memory_writes_across_pages,
            &test_memory_gives_its_frames_back,
            &test_new_process_has_stack_and_exit_stub,
            &test_forked_memory_is_copied_on_write,
        ]);
    }
}
