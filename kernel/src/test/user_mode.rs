//! Tests of programs in user mode: each starts a tiny hand-assembled
//! program (wrapped as a K image, which loads at `USER_BASE` as is) and
//! checks how it ends. Programs that fault are counted in
//! `stats::PROGRAMS_KILLED`; ones ended with `kill` aren't.

use alloc::string::String;
use alloc::vec::Vec;
use core::sync::atomic::Ordering;
use crate::filesys::backend::FsError;
use crate::filesys::fs_ipc::{fs_call, FsRequest, FsResponse};
use crate::loader;
use crate::process::{self, Console, USER_BASE};
use crate::scheduler::{self, wait::sleep_ms, TaskId};
use crate::stats::PROGRAMS_KILLED;
use crate::users::Uid;

// ---- a few AArch64 instructions -------------------------------------------------

const fn svc(n: u32) -> u32 { 0xd400_0001 | n << 5 }
const fn movz(rd: u32, imm: u32, shift: u32) -> u32 { 0xd280_0000 | (shift / 16) << 21 | imm << 5 | rd }
const fn movk(rd: u32, imm: u32, shift: u32) -> u32 { 0xf280_0000 | (shift / 16) << 21 | imm << 5 | rd }

/// `x{rd} = value`, in four instructions.
fn mov64(rd: u32, value: u64) -> [u32; 4] {
    let part = |i: u32| ((value >> (16 * i)) & 0xffff) as u32;
    [movz(rd, part(0), 0), movk(rd, part(1), 16), movk(rd, part(2), 32), movk(rd, part(3), 48)]
}

const EXIT: u32 = svc(0);
const LOOP: u32 = 0x1400_0000;          // b .
const RET: u32 = 0xd65f_03c0;           // ret
const BRK: u32 = 0xd420_0000;           // brk #0: faults, so the program is killed
const LDR_X0_X1: u32 = 0xf940_0020;     // ldr x0, [x1]
const STR_X0_X1: u32 = 0xf900_0020;     // str x0, [x1]
const STR_XZR_X0: u32 = 0xf900_001f;    // str xzr, [x0]
const CMN_X0_1: u32 = 0xb100_041f;      // cmn x0, #1 (is x0 == u64::MAX?)
const B_EQ_SKIP: u32 = 0x5400_0040;     // b.eq over the next instruction
const CBZ_X0_SKIP: u32 = 0xb400_0040;   // cbz x0, over the next instruction
const CBNZ_X0_SKIP: u32 = 0xb500_0040;  // cbnz x0, over the next instruction
const ADD_X1_X0_X2: u32 = 0x8b02_0001;  // add x1, x0, x2
const STR_XZR_X1: u32 = 0xf900_003f;    // str xzr, [x1]
const MOV_X19_X0: u32 = 0xaa00_03f3;    // mov x19, x0
const MOV_X0_X19: u32 = 0xaa13_03e0;    // mov x0, x19
const MOV_X0_SP: u32 = 0x9100_03e0;     // mov x0, sp
const SUB_SP_1M: u32 = 0xd144_03ff;     // sub sp, sp, #1 MiB
const SUBS_X2_1: u32 = 0xf100_0442;     // subs x2, x2, #1
const B_NE_BACK_3: u32 = 0x54ff_ffa1;   // b.ne back three instructions
const B_NE_SKIP: u32 = 0x5400_0041;     // b.ne over the next instruction
const MASK_IRQS: u32 = 0xd503_42df;     // msr daifset, #2 (privileged)
const SUB_SP_4K: u32 = 0xd140_07ff;     // sub sp, sp, #4096
const STR_XZR_SP: u32 = 0xf900_03ff;    // str xzr, [sp]
const B_BACK_2: u32 = 0x17ff_fffe;      // b back two instructions

const KERNEL_ADDRESS: u64 = 0xffff_ff80_4020_0000;

/// A K image whose code is `code`, entered at its first instruction.
fn kbin(code: &[u32]) -> Vec<u8> {
    let mut image = Vec::new();
    image.extend_from_slice(b"KBIN");
    image.extend_from_slice(&1u32.to_le_bytes());
    image.extend_from_slice(&(USER_BASE as u64).to_le_bytes());
    image.extend_from_slice(&(code.len() as u64 * 4).to_le_bytes());
    image.extend_from_slice(&0u64.to_le_bytes());
    for word in code {
        image.extend_from_slice(&word.to_le_bytes());
    }
    image
}

fn start(code: &[u32]) -> TaskId {
    loader::start_image("test", "", &kbin(code), true, Console::Detached, None, &loader::Starter::caller()).expect("starting a test program")
}

fn running(id: TaskId) -> bool {
    scheduler::tasks().iter().any(|t| t.id == id)
}

/// Waits up to `ms` for task `id` to end.
fn ended_within(id: TaskId, ms: u64) -> bool {
    for _ in 0..ms / 10 {
        if !running(id) {
            return true;
        }
        sleep_ms(10);
    }
    !running(id)
}

/// Runs `code` to the end; returns whether it was killed for a fault.
fn run_to_end(code: &[u32]) -> bool {
    let killed_before = PROGRAMS_KILLED.load(Ordering::Relaxed);
    let id = start(code);
    assert!(ended_within(id, 2000), "test program didn't end");
    PROGRAMS_KILLED.load(Ordering::Relaxed) != killed_before
}

fn test_program_exits() {
    assert!(!run_to_end(&[movz(0, 0, 0), EXIT]));
}

fn test_returning_from_start_exits() {
    assert!(!run_to_end(&[RET]));
}

fn test_reading_kernel_memory_kills() {
    let mut code = Vec::from(mov64(1, KERNEL_ADDRESS));
    code.extend([LDR_X0_X1, EXIT]);
    assert!(run_to_end(&code));
}

fn test_writing_kernel_memory_kills() {
    let mut code = Vec::from(mov64(1, KERNEL_ADDRESS));
    code.extend([STR_X0_X1, EXIT]);
    assert!(run_to_end(&code));
}

fn test_privileged_instruction_kills() {
    assert!(run_to_end(&[MASK_IRQS, EXIT]));
}

fn test_stack_overflow_hits_guard_page() {
    assert!(run_to_end(&[SUB_SP_4K, STR_XZR_SP, B_BACK_2]));
}

fn test_syscall_with_kernel_pointer_fails() {
    // read_line into kernel memory must return u64::MAX, not write there.
    let mut code = Vec::from(mov64(0, KERNEL_ADDRESS));
    code.extend([movz(1, 64, 0), svc(3), CMN_X0_1, B_EQ_SKIP, BRK, EXIT]);
    assert!(!run_to_end(&code));
    // write_bytes from kernel memory: ignored, and the kernel carries on.
    let mut code = Vec::from(mov64(0, KERNEL_ADDRESS));
    code.extend([movz(1, 64, 0), svc(2), EXIT]);
    assert!(!run_to_end(&code));
}

fn test_heap_memory_is_the_programs_own() {
    // alloc(100), write to it, free it; free must return 0.
    let code = [
        movz(0, 100, 0), movz(16, 0, 0), svc(4),
        STR_XZR_X0,
        movz(16, 6, 0), svc(4),
        CBZ_X0_SKIP, BRK, EXIT,
    ];
    assert!(!run_to_end(&code));
}

fn test_programs_have_separate_memory() {
    // One program writes to its memory and keeps running; another reads
    // the same address in its own address space, and must see zero. (It's
    // in the page holding each one's code: only that much is mapped.)
    let address = (USER_BASE + 0x800) as u64;
    let mut writer = Vec::from(mov64(1, address));
    writer.extend([movz(0, 0x1234, 0), STR_X0_X1, LOOP]);
    let writer = start(&writer);
    sleep_ms(50);
    let mut reader = Vec::from(mov64(1, address));
    reader.extend([LDR_X0_X1, CBZ_X0_SKIP, BRK, EXIT]);
    let killed = run_to_end(&reader);
    process::kill(writer).unwrap();
    assert!(ended_within(writer, 1000));
    assert!(!killed, "a program saw another's memory");
}

fn test_big_allocation_grows_the_heap() {
    // alloc(64 MiB), more than a program used to get in all, then write
    // its first and last words.
    let mut code = Vec::from(mov64(0, 64 << 20));
    code.extend([movz(16, 0, 0), svc(4), CBNZ_X0_SKIP, BRK]);
    code.extend(mov64(2, (64 << 20) - 8));
    code.extend([ADD_X1_X0_X2, STR_XZR_X0, STR_XZR_X1, EXIT]);
    assert!(!run_to_end(&code));
}

fn test_big_program_image_loads() {
    // A 24 MiB image: an exit, then zeroes.
    let mut code = alloc::vec![0u32; 6 << 20];
    code[0] = EXIT;
    assert!(!run_to_end(&code));
}

fn test_many_programs_at_once() {
    // Well past the 16 slots programs used to be limited to.
    let ids: Vec<TaskId> = (0..40).map(|_| start(&[LOOP])).collect();
    sleep_ms(100);
    assert!(ids.iter().all(|&id| running(id)));
    assert!(process::list().len() >= 40);
    for &id in &ids {
        process::kill(id).unwrap();
    }
    assert!(ids.iter().all(|&id| ended_within(id, 2000)));
}

fn test_finished_programs_give_memory_back() {
    // Give the loader task a moment to reap what earlier tests left.
    // Frames the kernel heap grows into meanwhile don't count.
    let free = || crate::mm::frame::stats().0 * crate::mm::layout::PAGE_SIZE + crate::mm::allocator::ALLOCATOR.heap_size().0;
    sleep_ms(200);
    let before = free();
    let mut code = Vec::from(mov64(0, 8 << 20));
    code.extend([movz(16, 0, 0), svc(4), EXIT]);
    assert!(!run_to_end(&code));
    sleep_ms(200);
    assert_eq!(free(), before, "a program's pages weren't freed");
}

fn memory_of(id: TaskId) -> usize {
    process::list().iter().find(|p| p.task == id).map_or(0, |p| p.memory)
}

fn test_freed_heap_pages_go_back() {
    // alloc(8 MiB), wait, free it, then loop.
    let mut code = Vec::from(mov64(0, 8 << 20));
    code.extend([movz(16, 0, 0), svc(4), MOV_X19_X0]);
    code.extend([movz(0, 300, 0), movz(16, 0, 0), svc(7)]);
    code.extend([MOV_X0_X19, movz(16, 6, 0), svc(4), LOOP]);
    let id = start(&code);
    sleep_ms(150);
    let holding = memory_of(id);
    sleep_ms(400);
    let after = memory_of(id);
    process::kill(id).unwrap();
    assert!(ended_within(id, 1000));
    assert!(holding >= 8 << 20, "the allocation wasn't mapped: {} bytes", holding);
    assert!(after < 1 << 20, "freeing didn't give the pages back: {} bytes", after);
}

fn test_stack_grows_on_demand() {
    // Use 4 MiB of stack, a page at a time, then exit: it starts with
    // 16 KiB, and must grow rather than be killed.
    let code = [movz(2, 1024, 0), SUB_SP_4K, STR_XZR_SP, SUBS_X2_1, B_NE_BACK_3, EXIT];
    assert!(!run_to_end(&code));
}

fn test_syscall_buffer_on_untouched_stack() {
    // read_line into a buffer 1 MiB down the stack, never touched: the
    // kernel must grow the stack, not call the pointer bad. (It's given a
    // line to read: at the end of its input it would get -1 too.)
    let code = [SUB_SP_1M, MOV_X0_SP, movz(1, 64, 0), svc(3), CMN_X0_1, B_NE_SKIP, BRK, EXIT];
    let (r, w) = crate::fd::pipe();
    w.write(b"line\n", true).unwrap();
    let killed_before = PROGRAMS_KILLED.load(Ordering::Relaxed);
    let id = start_with(&code, [r, crate::fd::null(), crate::fd::null()]);
    assert!(ended_within(id, 2000), "test program didn't end");
    assert_eq!(PROGRAMS_KILLED.load(Ordering::Relaxed), killed_before);
}

fn test_kill_ends_a_looping_program() {
    let id = start(&[LOOP]);
    sleep_ms(50);
    assert!(running(id));
    process::kill(id).unwrap();
    assert!(ended_within(id, 1000));
}

fn test_killed_programs_sound_stops() {
    // snd(440) (svc 16, sub-command 0), then loop: its tone plays until
    // it's killed, and stops once it's been reaped.
    let id = start(&[movz(0, 440, 0), movz(16, 0, 0), svc(16), LOOP]);
    let sounding_within = |ms: u64, want: bool| (0..ms / 10).any(|_| { sleep_ms(10); crate::sound::busy() == want });
    assert!(sounding_within(1000, true), "the program's tone never started");
    process::kill(id).unwrap();
    assert!(ended_within(id, 1000));
    assert!(sounding_within(1000, false), "the tone outlived its program");
}

fn test_kill_wakes_a_sleeping_program() {
    // sleep_ms(60000), then exit: killing it mustn't wait a minute.
    let id = start(&[movz(0, 60000, 0), movz(16, 0, 0), svc(7), EXIT]);
    sleep_ms(50);
    process::kill(id).unwrap();
    assert!(ended_within(id, 1000));
}

fn program_cores() -> Vec<usize> {
    scheduler::PROGRAM_CORES.iter().copied().filter(|&c| scheduler::is_running(c)).collect()
}

fn core_of(id: TaskId) -> usize {
    scheduler::tasks().iter().find(|t| t.id == id).unwrap().core
}

fn test_programs_run_on_program_cores() {
    let cores = program_cores();
    let ids: Vec<TaskId> = (0..4).map(|_| start(&[LOOP])).collect();
    sleep_ms(50);
    let used: Vec<usize> = ids.iter().map(|&id| core_of(id)).collect();
    for &id in &ids {
        process::kill(id).unwrap();
        assert!(ended_within(id, 1000));
    }
    if cores.is_empty() {
        assert!(used.iter().all(|&c| c == 0), "no program cores: programs belong on core 0");
    } else {
        assert!(used.iter().all(|c| cores.contains(c)), "a program ran outside the program cores: {:?}", used);
        // Spread out, not all piled onto one core.
        assert!(cores.iter().all(|c| used.contains(c)), "programs not spread over {:?}: {:?}", cores, used);
    }
}

fn test_programs_run_in_parallel() {
    // Two busy programs, on two cores, each get (nearly) a whole core.
    if program_cores().len() < 2 {
        return;
    }
    let ids = [start(&[LOOP]), start(&[LOOP])];
    let ticks = |id: TaskId| scheduler::tasks().iter().find(|t| t.id == id).unwrap().ticks;
    sleep_ms(50);
    let before = ids.map(ticks);
    sleep_ms(500);
    let after = ids.map(ticks);
    for &id in &ids {
        process::kill(id).unwrap();
        assert!(ended_within(id, 1000));
    }
    // 500 ms is 50 ticks; sharing one core would give each about 25.
    for i in 0..2 {
        assert!(after[i] - before[i] >= 40, "program {} only ran {} of 50 ticks", i, after[i] - before[i]);
    }
}

fn test_idle_cores_stop_ticking() {
    // With no programs, the program cores are idle: they should sleep
    // through their ticks (tickless idle), yet still count the time as
    // idle. 500 ms is 50 ticks.
    use crate::arch::timer::CORE_TICKS;
    let cores = program_cores();
    let before: Vec<_> = cores.iter().map(|&c| (CORE_TICKS[c].load(Ordering::Relaxed), scheduler::idle_ticks(c))).collect();
    sleep_ms(500);
    for (&c, &(irqs, idle)) in cores.iter().zip(&before) {
        let woke = CORE_TICKS[c].load(Ordering::Relaxed) - irqs;
        assert!(woke <= 5, "idle core {} took {} timer interrupts in 500 ms", c, woke);
        let counted = scheduler::idle_ticks(c) - idle;
        assert!(counted >= 40, "idle core {} counted only {} of 50 ticks as idle", c, counted);
    }
}

fn test_wakeups_reach_program_cores_quickly() {
    // sleep_ms(10) five times, then exit: each sleep is woken by its own
    // core's timer, but the exit is noticed through a kick from that core
    // to this one. The whole thing should take about 50 ms, not more than
    // double that.
    let mut code = Vec::new();
    for _ in 0..5 {
        code.extend([movz(0, 10, 0), movz(16, 0, 0), svc(7)]);
    }
    code.push(EXIT);
    let started = crate::arch::timer::uptime_ms();
    assert!(!run_to_end(&code));
    let took = crate::arch::timer::uptime_ms() - started;
    assert!(took < 150, "five 10 ms sleeps took {} ms", took);
}

// ---- exit statuses and file descriptors -------------------------------------------

/// Waits up to `ms` for program `id` to end and be reaped, and returns its
/// exit status.
fn status_within(id: TaskId, ms: u64) -> i32 {
    ended_status_within(id, ms).unwrap_or_else(|| panic!("program {} didn't end", id))
}

/// status_within, but None if it hasn't ended by then.
fn ended_status_within(id: TaskId, ms: u64) -> Option<i32> {
    for _ in 0..ms / 10 {
        if let Some(status) = process::exit_status(id) {
            return Some(status.expect("an ended program has a status"));
        }
        sleep_ms(10);
    }
    None
}

/// Starts `code` with `stdio` as its stdin, stdout and stderr.
fn start_with(code: &[u32], stdio: [crate::fd::Fd; 3]) -> TaskId {
    loader::start_image("test", "", &kbin(code), true, Console::Detached, Some(stdio), &loader::Starter::caller()).expect("starting a test program")
}

fn test_exit_status() {
    assert_eq!(status_within(start(&[movz(0, 42, 0), EXIT]), 2000), 42);
    assert_eq!(status_within(start(&[movz(0, 0x1ff, 0), EXIT]), 2000), 0xff, "kept to 0-255");
    assert_eq!(status_within(start(&[movz(0, 7, 0), RET]), 2000), 0, "returning from _start is exit(0)");
    // A fault ends a program without a handler as its signal does on Unix:
    // brk is SIGTRAP, 128 + 5.
    assert_eq!(status_within(start(&[BRK]), 2000), 128 + process::SIGTRAP as i32);
    let looping = start(&[LOOP]);
    sleep_ms(20);
    process::kill(looping).unwrap();
    assert_eq!(status_within(looping, 2000), process::STATUS_KILLED);
}

fn test_stdout_goes_into_a_pipe() {
    // write_bytes("hi there", 8), then exit; the text sits after the code.
    let text = b"hi there";
    let mut code = Vec::from(mov64(0, 0));
    code.extend([movz(1, text.len() as u32, 0), svc(2), movz(0, 0, 0), EXIT]);
    let data_at = USER_BASE as u64 + code.len() as u64 * 4;
    code[..4].copy_from_slice(&mov64(0, data_at));
    code.extend(text.chunks(4).map(|c| u32::from_le_bytes(c.try_into().unwrap())));
    let (r, w) = crate::fd::pipe();
    let id = start_with(&code, [crate::fd::null(), w, crate::fd::null()]);
    assert_eq!(status_within(id, 2000), 0);
    let mut buf = [0u8; 32];
    assert_eq!(r.read(&mut buf, true), Ok(Some(text.len())));
    assert_eq!(&buf[..text.len()], text);
    assert_eq!(r.read(&mut buf, true), Ok(Some(0)), "the program's end closed the pipe's write end");
}

fn test_read_line_from_a_pipe() {
    // readln(sp - 64, 64), then exit with its result as the status.
    let code = [0xd101_03ff /* sub sp, sp, #64 */, MOV_X0_SP, movz(1, 64, 0), svc(3), EXIT];
    let (r, w) = crate::fd::pipe();
    w.write(b"hello\nnext\n", true).unwrap();
    drop(w);
    assert_eq!(status_within(start_with(&code, [r, crate::fd::null(), crate::fd::null()]), 2000), 5, "the first line, without its newline");
    let (r, w) = crate::fd::pipe();
    drop(w);
    assert_eq!(status_within(start_with(&code, [r, crate::fd::null(), crate::fd::null()]), 2000), 0xff, "-1 at the end of the input");
}

/// make test gives QEMU an xHCI controller with a USB keyboard and mouse:
/// both get set up.
fn test_usb_keyboard_and_mouse_attach() {
    let deadline = crate::arch::timer::deadline_after_ms(5000);
    while crate::drivers::usb::input_devices() < 2 && !crate::arch::timer::passed(deadline) {
        crate::scheduler::wait::sleep_ms(50);
    }
    assert_eq!(crate::drivers::usb::input_devices(), 2);
}

fn test_kernel_tasks_cant_be_killed() {
    let shell = scheduler::tasks().iter().find(|t| t.name == "shell").map(|t| t.id).unwrap();
    assert!(process::kill(shell).is_err());
    assert!(running(shell));
}

// ---- tcc --------------------------------------------------------------------

fn write_file(path: &str, data: &str) {
    let written = fs_call(FsRequest::Write { cwd: "/".into(), path: path.into(), data: data.as_bytes().to_vec() });
    assert!(matches!(written, FsResponse::Ok), "writing {}", path);
}

fn read_file(path: &str) -> Option<Vec<u8>> {
    match fs_call(FsRequest::Read { cwd: "/".into(), path: path.into() }) {
        FsResponse::Data(data) => Some(data),
        _ => None,
    }
}

fn remove_file(path: &str) {
    fs_call(FsRequest::Remove { cwd: "/".into(), path: path.into() });
}

/// Runs program `path` with `args`, detached, and waits up to `ms` for it.
/// Returns its exit status, and what it printed (stdout and stderr).
fn run_program(path: &str, args: &str, ms: u64) -> (i32, String) {
    run_program_in(None, path, args, ms)
}

/// `run_program`, with `input` as its stdin (then end of file).
fn run_program_with_input(path: &str, args: &str, input: &str, ms: u64) -> (i32, String) {
    run_program_full(None, path, args, Some(input), ms)
}

/// `run_program`, started in folder `cwd` if given.
fn run_program_in(cwd: Option<&str>, path: &str, args: &str, ms: u64) -> (i32, String) {
    run_program_full(cwd, path, args, None, ms)
}

/// Runs `path` with `args` in `cwd` (if given), with `input` as its stdin
/// (else nothing), and waits up to `ms` for it.
fn run_program_full(cwd: Option<&str>, path: &str, args: &str, input: Option<&str>, ms: u64) -> (i32, String) {
    let (r, w) = crate::fd::pipe();
    let stdin = match input {
        Some(text) => {
            let (in_r, in_w) = crate::fd::pipe();
            in_w.write(text.as_bytes(), true).expect("writing a test program's input");
            // Dropping the only writer: end of file after the input.
            in_r
        }
        None => crate::fd::null(),
    };
    let stdio = [stdin, w.clone(), w];
    let id = match cwd {
        None => loader::spawn(path, args, Console::Detached, Some(stdio)),
        Some(cwd) => {
            let b64 = read_file(path).unwrap_or_else(|| panic!("no {}", path));
            let mut image = alloc::vec![0u8; b64.len()];
            let len = base64::Engine::decode_slice(&base64::engine::general_purpose::STANDARD, &b64, &mut image).expect("a base64 program");
            image.truncate(len);
            let mut starter = loader::Starter::caller();
            starter.cwd = String::from(cwd);
            loader::start_image("test", args, &image, false, Console::Detached, Some(stdio), &starter)
        }
    }.unwrap_or_else(|e| panic!("can't run {}: {}", path, e));
    let status = ended_status_within(id, ms);
    let mut printed = Vec::new();
    let mut buf = [0u8; 512];
    while let Ok(Some(n @ 1..)) = r.read(&mut buf, false) {
        printed.extend_from_slice(&buf[..n]);
    }
    let printed = String::from_utf8_lossy(&printed).into_owned();
    // A program that hangs: say where its threads (and its children's) are,
    // and what it printed before it stopped.
    let Some(status) = status else {
        let (free, total) = crate::mm::frame::stats();
        log::error!(
            "hung? frames: {:?} (free, total); fs call (busy, holder): {:?}; requests queued: {}, responses queued: {}",
            (free, total),
            crate::filesys::fs_ipc::call_busy(),
            !crate::filesys::fs_ipc::FS_REQUEST_QUEUE.is_empty(),
            !crate::filesys::fs_ipc::FS_RESPONSE_QUEUE.is_empty(),
        );
        let fs_ticks = || scheduler::tasks().iter().find(|t| t.name == "fs").map(|t| (t.ticks, t.state));
        let before = fs_ticks();
        let reads = crate::stats::DISK_READS.load(core::sync::atomic::Ordering::Relaxed);
        sleep_ms(1000);
        log::error!(
            "hung? fs task over 1 s: {:?} -> {:?}, disk reads {}",
            before,
            fs_ticks(),
            crate::stats::DISK_READS.load(core::sync::atomic::Ordering::Relaxed) - reads
        );
        if let Some(fs) = scheduler::tasks().iter().find(|t| t.name == "fs") {
            let trace: Vec<String> = scheduler::kernel_backtrace(fs.id).iter().map(|a| alloc::format!("{:#x}", a)).collect();
            log::error!("hung? fs backtrace: {}", trace.join(" "));
        }
        for t in scheduler::tasks() {
            log::error!("hung? task {} '{}' {} on core {}, {} ticks", t.id, t.name, t.state, t.core, t.ticks);
            if let Some((pc, lr, x16, x0, x1, pid)) = scheduler::user_context(t.id) {
                // x0/x1 may be a path and its length (fd_open).
                let text = process::peek_string(pid, x0 as usize, x1 as usize).unwrap_or_default();
                log::error!("hung? task {} '{}' {} on core {}: pc {:#x} lr {:#x} x16 {} x0 {:#x} x1 {} {:?}", t.id, t.name, t.state, t.core, pc, lr, x16, x0, x1, text);
            }
        }
        panic!("{} didn't end in {} ms; it printed:\n{}", path, ms, printed)
    };
    (status, printed)
}

// ---- users -------------------------------------------------------------------

const ALICE: Uid = 1000;
const BOB: Uid = 1001;

fn fs_as(uid: Uid, req: FsRequest) -> FsResponse {
    crate::filesys::fs_ipc::fs_call_as(uid, req)
}

fn denied(resp: FsResponse) -> bool {
    matches!(resp, FsResponse::Err(FsError::PermissionDenied))
}

/// A folder only alice can see into, with a file in it.
fn make_alices_folder() {
    remove_tree("/permtest");
    assert!(matches!(fs_call(FsRequest::Mkdir { cwd: "/".into(), path: "/permtest".into() }), FsResponse::Ok));
    write_file("/permtest/secret.txt", "alice's");
    assert!(matches!(fs_call(FsRequest::Chown { cwd: "/".into(), path: "/PermTest".into(), uid: ALICE }), FsResponse::Ok));
    assert!(matches!(fs_call(FsRequest::Chmod { cwd: "/".into(), path: "/permtest".into(), read: Some(false), write: Some(false) }), FsResponse::Ok));
}

fn remove_tree(path: &str) {
    if let FsResponse::Listing(entries) = fs_call(FsRequest::List { cwd: "/".into(), path: path.into() }) {
        for e in entries.iter().filter(|e| e.name != "." && e.name != "..") {
            remove_tree(&alloc::format!("{}/{}", path, e.name));
        }
    }
    remove_file(path);
}

fn test_private_folders_and_system_files() {
    make_alices_folder();
    let read = |uid| fs_as(uid, FsRequest::Read { cwd: "/".into(), path: "/permtest/secret.txt".into() });
    assert!(matches!(read(ALICE), FsResponse::Data(_)));
    assert!(denied(read(BOB)), "bob read alice's file");
    assert!(denied(fs_as(BOB, FsRequest::List { cwd: "/permtest".into(), path: ".".into() })));
    assert!(denied(fs_as(BOB, FsRequest::Write { cwd: "/".into(), path: "/bin/x".into(), data: Vec::new() })));
    assert!(denied(fs_as(ALICE, FsRequest::Remove { cwd: "/".into(), path: "/permtest".into() })), "alice removed a folder in /");
    assert!(denied(fs_as(BOB, FsRequest::Chmod { cwd: "/".into(), path: "/permtest".into(), read: Some(true), write: None })));
    assert!(matches!(fs_as(ALICE, FsRequest::Write { cwd: "/permtest".into(), path: "new.txt".into(), data: Vec::new() }), FsResponse::Ok));
    match fs_call(FsRequest::Attrs { cwd: "/".into(), path: "/permtest/new.txt".into() }) {
        FsResponse::Attrs(a) => assert_eq!((a.owner, a.read, a.write), (ALICE, false, false)),
        _ => panic!("no attributes for /permtest/new.txt"),
    }
    remove_tree("/permtest");
    match fs_call(FsRequest::Attrs { cwd: "/".into(), path: "/".into() }) {
        FsResponse::Attrs(a) => assert_eq!(a.owner, crate::users::ROOT),
        _ => panic!("no attributes for /"),
    }
    assert!(matches!(fs_call(FsRequest::Mkdir { cwd: "/".into(), path: "/permtest".into() }), FsResponse::Ok));
    match fs_call(FsRequest::Attrs { cwd: "/".into(), path: "/permtest".into() }) {
        FsResponse::Attrs(a) => assert_eq!(a.owner, crate::users::ROOT, "the old entry outlived its folder"),
        _ => panic!("no attributes for /permtest"),
    }
    remove_tree("/permtest");
}

/// Programs act as whoever started them: bob's cat can't read alice's
/// file, and bob can't end alice's programs (root can).
fn test_programs_act_as_who_started_them() {
    make_alices_folder();
    scheduler::set_current_uid(BOB);
    let (status, printed) = run_program("/bin/cat.elf.b64", "/permtest/secret.txt", 5_000);
    let open = crate::fd::open("/".into(), "/permtest/secret.txt", crate::fd::O_RDONLY).is_ok();
    scheduler::set_current_uid(ALICE);
    let writes = crate::fd::open("/".into(), "/bin/ls.elf.b64", crate::fd::O_WRONLY).map(drop);
    let (alice_status, alice_printed) = run_program("/bin/cat.elf.b64", "/permtest/secret.txt", 5_000);
    let alices = start_with(&[0x1400_0000 /* b . */], [crate::fd::null(), crate::fd::null(), crate::fd::null()]);
    scheduler::set_current_uid(BOB);
    let bob_kill = process::kill(alices);
    scheduler::set_current_uid(crate::users::ROOT);
    assert_ne!(status, 0, "bob's cat read alice's file: {}", printed);
    assert!(printed.contains("permission denied"), "cat said: {}", printed);
    assert!(!open, "bob opened alice's file");
    assert_eq!(writes.err().as_deref(), Some("permission denied"));
    assert_eq!((alice_status, alice_printed.as_str()), (0, "alice's"));
    assert!(bob_kill.is_err(), "bob ended alice's program");
    assert!(running(alices));
    process::kill(alices).expect("root ends anyone's program");
    status_within(alices, 2000);
    remove_tree("/permtest");
}

/// A program starts in the folder of whoever started it, and its
/// relative paths start there, wherever the shell is.
fn test_programs_have_their_own_folder() {
    make_alices_folder();
    let (status, printed) = run_program_in(Some("/permtest"), "/bin/cat.elf.b64", "secret.txt", 5_000);
    assert_eq!((status, printed.as_str()), (0, "alice's"));
    let (status, printed) = run_program_in(Some("/permtest"), "/bin/ls.elf.b64", "", 5_000);
    assert_eq!(status, 0, "ls failed: {}", printed);
    assert!(printed.contains("secret.txt"), "ls listed: {}", printed);
    remove_tree("/permtest");
}

const TCC: &str = "/bin/tcc.elf.b64";

/// Compiles C `source` into `program` with /bin/tcc (from `make disk`),
/// by way of `source_path`. Returns tcc's status and what it printed.
fn tcc_compile(source_path: &str, source: &str, program: &str) -> (i32, String) {
    assert!(read_file(TCC).is_some(), "no {} on the disk: run `make disk`", TCC);
    remove_file(program);
    write_file(source_path, source);
    run_program(TCC, &alloc::format!("-o {} {}", program, source_path), 30_000)
}

/// Faults are signals (/programs/fault_demo): SIGSEGV with si_addr and
/// si_code and a ucontext the handler changes to carry on, guard pages
/// mprotect really protects and the handler opens, write and execute
/// protection on pages in use, generated code, SIGILL and SIGTRAP, a
/// thread's stack overflow handled on its sigaltstack, EFAULT for
/// syscalls, and 139 for a fault without a handler.
fn test_faults_are_signals() {
    let (status, printed) = run_program("/programs/fault_demo.elf.b64", "", 30_000);
    assert_eq!((status, printed.as_str()), (0, "faults ok\n"));
}

/// libffi (/programs/ffi_demo, with /.kos/lib/libffi.dylib): a variadic
/// call, mixed arguments, structs in and out, and a closure called by qsort.
fn test_libffi() {
    let (status, printed) = run_program("/programs/ffi_demo.elf.b64", "", 30_000);
    assert_eq!((status, printed.as_str()), (0, "ffi ok\n"));
}

/// C++ (/programs/cxx_demo, against libc++.dylib, libc++abi.dylib and
/// libunwind.dylib): exceptions, RTTI, static constructors, threads,
/// iostreams, std::format, regex, filesystem, random_device, and wide
/// characters (wstring, wide streams, the C library's wchar.h).
fn test_cxx_runs() {
    let (status, printed) = run_program("/programs/cxx_demo.elf.b64", "", 30_000);
    // std::wcout writes wide text as UTF-8.
    assert_eq!((status, printed.as_str()), (0, "wide: h\u{e9}llo \u{4e16}\u{754c}\nc++ ok\n"));
}

/// Programs share their libraries' pages: six copies of /bin/cat waiting
/// on a pipe take far less memory than six copies of libc.dylib (about
/// 100 pages) would.
fn test_programs_share_library_pages() {
    const N: usize = 6;
    // Once first, so the cache has the files.
    let (status, _) = run_program("/bin/cat.elf.b64", "/.kos/pkg/sources", 10_000);
    assert_eq!(status, 0);
    let (r, w) = crate::fd::pipe();
    let (free_before, _) = crate::mm::frame::stats();
    let ids: Vec<TaskId> = (0..N)
        .map(|_| loader::spawn("/bin/cat.elf.b64", "", Console::Detached, Some([r.clone(), crate::fd::null(), crate::fd::null()])).expect("starting cat"))
        .collect();
    // Until they're all waiting for input.
    sleep_ms(500);
    let (free_after, _) = crate::mm::frame::stats();
    let per_program = free_before.saturating_sub(free_after) / N;
    log::info!("{} cats running: {} pages each", N, per_program);
    drop(w);
    drop(r);
    for id in ids {
        assert_eq!(ended_status_within(id, 5_000), Some(0));
    }
    assert!(per_program < 64, "each cat takes {} pages", per_program);
}

/// /bin/tcc links programs with /.kos/lib/libc.dylib by default, builds
/// libraries with -shared, and a program it built can dlopen one and be
/// called back by it (-rdynamic). -static still makes a static program.
fn test_tcc_builds_dynamic_programs_and_libraries() {
    const PLUGIN_SOURCE: &str = "/tcc-plug.c";
    const PLUGIN: &str = "/libtccplug.dylib";
    const HOST_SOURCE: &str = "/tcc-host.c";
    const HOST: &str = "/tcc-host.elf";
    remove_file(PLUGIN);
    write_file(PLUGIN_SOURCE, r#"
int host_twice(int);
static int counter = 40;
int plug_value(void) { return ++counter; }
int plug_call_host(int x) { return host_twice(x) + 1; }
"#);
    let (status, printed) = run_program(TCC, &alloc::format!("-shared -o {} {}", PLUGIN, PLUGIN_SOURCE), 30_000);
    assert_eq!(status, 0, "tcc -shared failed: {}", printed);
    write_file(HOST_SOURCE, r#"
#include <stdio.h>
#include <dlfcn.h>
int host_twice(int x) { return 2 * x; }
int main(void) {
    void* h = dlopen("/libtccplug.dylib", RTLD_NOW);
    if (!h) { printf("dlopen: %s\n", dlerror()); return 1; }
    int (*value)(void) = dlsym(h, "plug_value");
    int (*call)(int) = dlsym(h, "plug_call_host");
    if (!value || !call) { printf("dlsym: %s\n", dlerror()); return 1; }
    int a = value(), b = value();
    printf("%d %d %d\n", a, b, call(20));
    return dlclose(h);
}
"#);
    // -rdynamic: the plugin calls host_twice.
    let (status, printed) = run_program(TCC, &alloc::format!("-rdynamic -o {} {}", HOST, HOST_SOURCE), 30_000);
    assert_eq!(status, 0, "tcc failed: {}", printed);
    let image = read_file(HOST).expect("tcc made no program");
    assert!(image.windows(15).any(|w| w == b"/.kos/lib/ld.so"), "not dynamically linked");
    let (status, printed) = run_program(HOST, "", 10_000);
    assert_eq!((status, printed.as_str()), (0, "41 42 41\n"));

    let (status, printed) = run_program(TCC, &alloc::format!("-static -o {} {}", HOST, HOST_SOURCE), 30_000);
    assert_eq!(status, 0, "tcc -static failed: {}", printed);
    let image = read_file(HOST).expect("tcc made no program");
    assert!(!image.windows(15).any(|w| w == b"/.kos/lib/ld.so"), "-static made a dynamic program");
    // A static program can't load libraries.
    let (status, printed) = run_program(HOST, "", 10_000);
    assert_eq!(status, 1, "{}", printed);
    assert!(printed.starts_with("dlopen: this program is statically linked"), "{}", printed);
    for f in [PLUGIN_SOURCE, PLUGIN, HOST_SOURCE, HOST] {
        remove_file(f);
    }
}

/// /bin/tcc compiles a C program on KOS, and what it makes runs. A
/// program that doesn't compile gives no output file, and tcc fails.
fn test_tcc_compiles_and_runs_a_program() {
    const SOURCE: &str = "/tcc-test.c";
    const PROGRAM: &str = "/tcc-test.elf";
    const RESULT: &str = "/tcc-test.txt";
    remove_file(RESULT);
    let (status, printed) = tcc_compile(SOURCE, r#"
#include <stdio.h>
#include <string.h>

static int square(int x) { return x * x; }

int main(int argc, char** argv) {
    FILE* f = fopen("/tcc-test.txt", "w");
    fprintf(f, "%d %s %d", square(argc + 5), argv[1], (int)strlen(argv[2]));
    fclose(f);
    return 0;
}
"#, PROGRAM);
    assert_eq!(status, 0, "tcc failed: {}", printed);
    assert!(read_file(PROGRAM).is_some(), "tcc made no program");
    let (status, printed) = run_program(PROGRAM, "hello abc", 5_000);
    assert_eq!(status, 0, "the program failed: {}", printed);
    let result = read_file(RESULT).map(|d| String::from_utf8_lossy(&d).into_owned());
    assert_eq!(result.as_deref(), Some("64 hello 3"));

    let (status, printed) = tcc_compile(SOURCE, "int main(void) { return nothing_called_this; }\n", PROGRAM);
    assert_ne!(status, 0, "tcc succeeded on code with an error");
    assert!(printed.contains("nothing_called_this"), "tcc didn't say what was wrong: {}", printed);
    assert!(read_file(PROGRAM).is_none(), "tcc made a program from code with an error");
    for path in [SOURCE, PROGRAM, RESULT] {
        remove_file(path);
    }
}

/// POSIX's file calls, from a program tcc compiles on KOS: open, write,
/// lseek, fstat, fcntl's F_DUPFD, stat, access, mkdir, rename (into a
/// folder, over a file, changing only case, and of a folder), opendir and
/// readdir, rmdir and unlink with their errno values, and getcwd.
fn test_posix_file_calls() {
    const SOURCE: &str = "/posix-test.c";
    const PROGRAM: &str = "/posix-test.elf";
    remove_tree("/posixtest");
    let (status, printed) = tcc_compile(SOURCE, r#"
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/stat.h>

static int failures;
#define CHECK(c) do { if (!(c)) { printf("line %d: %s (errno %d)\n", __LINE__, #c, errno); failures++; } } while (0)

int main(void) {
    struct stat st;
    char buf[32] = { 0 };
    CHECK(mkdir("/posixtest", 0755) == 0);
    CHECK(mkdir("/posixtest", 0755) == -1 && errno == EEXIST);
    CHECK(chdir("/posixtest") == 0);
    CHECK(getcwd(buf, sizeof buf) && strcmp(buf, "/posixtest") == 0);

    int fd = open("a.txt", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    CHECK(fd >= 3);
    CHECK(write(fd, "hello world", 11) == 11);
    CHECK(fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size == 11);
    CHECK(lseek(fd, 6, SEEK_SET) == 6);
    CHECK(write(fd, "WORLD", 5) == 5);
    CHECK(fcntl(fd, F_DUPFD, 10) == 10);
    CHECK(close(fd) == 0 && close(10) == 0);
    CHECK(close(10) == -1 && errno == EBADF);

    CHECK(stat("a.txt", &st) == 0 && S_ISREG(st.st_mode) && st.st_size == 11);
    CHECK(stat(".", &st) == 0 && S_ISDIR(st.st_mode));
    CHECK(stat("nope", &st) == -1 && errno == ENOENT);
    CHECK(access("a.txt", R_OK | W_OK) == 0);
    CHECK(access("nope", F_OK) == -1 && errno == ENOENT);

    CHECK(mkdir("sub", 0755) == 0);
    CHECK(rename("a.txt", "sub/b.txt") == 0);
    CHECK(stat("a.txt", &st) == -1 && errno == ENOENT);
    fd = open("sub/b.txt", O_RDONLY);
    CHECK(read(fd, buf, sizeof buf - 1) == 11 && strcmp(buf, "hello WORLD") == 0);
    close(fd);
    fd = open("c.txt", O_WRONLY | O_CREAT, 0644);
    write(fd, "x", 1);
    close(fd);
    CHECK(rename("c.txt", "sub/b.txt") == 0);
    CHECK(stat("sub/b.txt", &st) == 0 && st.st_size == 1);
    CHECK(rename("sub/b.txt", "sub/B.txt") == 0);

    DIR* d = opendir("sub");
    CHECK(d != NULL);
    int n = 0;
    struct dirent* e;
    while (d && (e = readdir(d))) {
        n++;
        CHECK(strcmp(e->d_name, "B.txt") == 0 && e->d_type == DT_REG);
    }
    CHECK(n == 1);
    if (d) closedir(d);
    CHECK(opendir("sub/B.txt") == NULL && errno == ENOTDIR);
    CHECK(opendir("nope") == NULL && errno == ENOENT);

    CHECK(rmdir("sub") == -1 && errno == ENOTEMPTY);
    CHECK(unlink("sub") == -1 && errno == EISDIR);
    CHECK(rmdir("sub/B.txt") == -1 && errno == ENOTDIR);
    CHECK(rename("sub", "sub/inside") == -1 && errno == EINVAL);
    CHECK(unlink("sub/B.txt") == 0);
    CHECK(rename("sub", "moved") == 0);
    CHECK(stat("moved", &st) == 0 && S_ISDIR(st.st_mode));
    CHECK(rmdir("moved") == 0);

    CHECK(isatty(1) == 0);
    CHECK(fstat(1, &st) == 0 && S_ISFIFO(st.st_mode));
    CHECK(chdir("/") == 0 && rmdir("/posixtest") == 0);
    printf("%d failed\n", failures);
    return failures != 0;
}
"#, PROGRAM);
    assert_eq!(status, 0, "tcc failed: {}", printed);
    let (status, printed) = run_program(PROGRAM, "", 10_000);
    assert_eq!((status, printed.as_str()), (0, "0 failed\n"));
    remove_file(SOURCE);
    remove_file(PROGRAM);
}

/// Phase 2's process calls, in a tcc-built program: argv[0], the
/// environment it starts with and passes on, posix_spawn(p) with a pipe
/// for stdout, waitpid and its macros, getppid, the exec family, and
/// their errno values.
fn test_posix_process_calls() {
    const SOURCE: &str = "/posix-proc.c";
    const PROGRAM: &str = "/posix-proc.elf";
    let (status, printed) = tcc_compile(SOURCE, r#"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <spawn.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <sys.h>

static int failures;
#define CHECK(c) do { if (!(c)) { printf("line %d: %s (errno %d)\n", __LINE__, #c, errno); failures++; } } while (0)

// Runs argv with stdout into a pipe; returns what it printed (in out) and
// its status.
static int run(int path_search, char* const argv[], char* const envp[], char* out, int max) {
    int fds[2];
    pipe(fds);
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, fds[1], 1);
    pid_t pid = -1;
    int err = path_search ? posix_spawnp(&pid, argv[0], &fa, NULL, argv, envp)
                          : posix_spawn(&pid, "/posix-proc", &fa, NULL, argv, envp);
    posix_spawn_file_actions_destroy(&fa);
    close(fds[1]);
    if (err) { printf("spawn: %d\n", err); close(fds[0]); return -1; }
    int n = 0, got;
    while (n < max - 1 && (got = read(fds[0], out + n, max - 1 - n)) > 0) n += got;
    out[n] = 0;
    close(fds[0]);
    int status;
    CHECK(waitpid(pid, &status, 0) == pid);
    return status;
}

int main(int argc, char** argv) {
    if (argc > 1 && !strcmp(argv[1], "child")) {
        printf("%s %s %s %d %d\n", argv[0], getenv("FOO"), getenv("PATH") ? getenv("PATH") : "-", getppid() > 0, argc);
        return 7;
    }
    if (argc > 1 && !strcmp(argv[1], "exec")) {
        execlp("echo", "echo", "from", "exec", (char*)NULL);
        return 99;
    }
    CHECK(!strcmp(argv[0], "posix-proc"));
    CHECK(getenv("PATH") && !strcmp(getenv("PATH"), "/bin"));
    CHECK(environ && environ[0]);
    CHECK(setenv("FOO", "bar baz", 1) == 0);

    char out[256];
    char* echo[] = { "echo", "hi", "there", NULL };
    int s = run(1, echo, environ, out, sizeof out);
    CHECK(WIFEXITED(s) && WEXITSTATUS(s) == 0 && !WIFSIGNALED(s));
    CHECK(!strcmp(out, "hi there\n"));

    char* child[] = { "kid", "child", "two words", NULL };
    s = run(0, child, environ, out, sizeof out);
    CHECK(WIFEXITED(s) && WEXITSTATUS(s) == 7);
    CHECK(!strcmp(out, "kid bar baz /bin 1 3\n"));

    char* env[] = { "FOO=given", NULL };
    s = run(0, child, env, out, sizeof out);
    CHECK(!strcmp(out, "kid given - 1 3\n"));

    char* exec[] = { "posix-proc", "exec", NULL };
    s = run(0, exec, environ, out, sizeof out);
    CHECK(WEXITSTATUS(s) == 0 && !strcmp(out, "from exec\n"));

    pid_t pid;
    char* none[] = { "nope", NULL };
    CHECK(posix_spawnp(&pid, "no-such-program", NULL, NULL, none, environ) == ENOENT);
    CHECK(execvp("no-such-program", none) == -1 && errno == ENOENT);
    CHECK(execv("/posix-proc.c", none) == -1 && errno == ENOEXEC);
    CHECK(waitpid(-1, &s, 0) == -1 && errno == ECHILD);

    // wait() for any child, and WNOHANG.
    char* yes[] = { "yes", NULL };
    pid_t a, b;
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 1, "/posix-proc.out", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    CHECK(posix_spawnp(&a, "echo", &fa, NULL, echo, environ) == 0);
    CHECK(posix_spawnp(&b, "yes", &fa, NULL, yes, environ) == 0);
    posix_spawn_file_actions_destroy(&fa);
    CHECK(waitpid(b, &s, WNOHANG) == 0);
    CHECK(wait(&s) == a && WEXITSTATUS(s) == 0);
    proc_kill(b);
    CHECK(wait(&s) == b);
    CHECK(wait(&s) == -1 && errno == ECHILD);
    unlink("/posix-proc.out");

    printf("%d failed\n", failures);
    return failures != 0;
}
"#, PROGRAM);
    assert_eq!(status, 0, "tcc failed: {}", printed);
    let (status, printed) = run_program(PROGRAM, "", 20_000);
    assert_eq!((status, printed.as_str()), (0, "0 failed\n"));
    remove_file(SOURCE);
    remove_file(PROGRAM);
}

/// What BEAM needs from POSIX, in a tcc-built program: mmap (lazy pages,
/// MAP_FIXED, PROT_NONE reservations, files, MADV_DONTNEED), clocks and
/// sleeping, signals (handlers, masks, SA_SIGINFO, interrupted sleeps,
/// registers kept, SIGCHLD, kill), poll and select, O_NONBLOCK, readv and
/// writev, pread, ftruncate, TCP sockets (to itself through the test's
/// port forward), addresses, termios, sysconf and getopt.
fn test_posix_system_calls() {
    const SOURCE: &str = "/posix-sys.c";
    const PROGRAM: &str = "/posix-sys.elf";
    let (status, printed) = tcc_compile(SOURCE, r#"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <time.h>
#include <poll.h>
#include <spawn.h>
#include <termios.h>
#include <netdb.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <sys/resource.h>
#include <pwd.h>
#include <langinfo.h>

static int failures;
#define CHECK(c) do { if (!(c)) { printf("line %d: %s (errno %d)\n", __LINE__, #c, errno); failures++; } } while (0)

static long long now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static volatile sig_atomic_t usr1, usr2, chld, info_sig;
static void on_usr1(int sig) { usr1++; errno = 12345; }
static void on_usr2(int sig) { usr2 = sig; }
static void on_chld(int sig) { chld++; }
static void on_info(int sig, siginfo_t* info, void* ctx) { info_sig = info->si_signo; }

static pid_t spawn_self(char** argv) {
    pid_t pid;
    return posix_spawn(&pid, "/posix-sys", NULL, NULL, argv, environ) == 0 ? pid : -1;
}

int main(int argc, char** argv) {
    // As a child: signal the parent after a while.
    if (argc == 4 && !strcmp(argv[1], "signal")) {
        struct timespec t = { 0, atoi(argv[3]) * 1000000L };
        nanosleep(&t, NULL);
        return kill(atoi(argv[2]), SIGUSR1) == 0 ? 0 : 1;
    }

    // ---- mmap
    char* p = mmap(NULL, 64 << 20, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(p != MAP_FAILED);
    if (p != MAP_FAILED) {
        CHECK(p[0] == 0 && p[(64 << 20) - 1] == 0);
        p[12345] = 7;
        p[50 << 20] = 9;
        CHECK(p[12345] == 7 && p[50 << 20] == 9);
        CHECK(madvise(p, 4096 * 4, MADV_DONTNEED) == 0 && p[12345] == 0);
        CHECK(munmap(p, 64 << 20) == 0);
    }
    // A big reservation, then part of it made usable (as BEAM does).
    char* r = mmap(NULL, 1UL << 30, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    CHECK(r != MAP_FAILED);
    char* q = mmap(r + (256 << 20), 1 << 20, PROT_READ | PROT_WRITE, MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(q == r + (256 << 20));
    q[100] = 'q';
    CHECK(mprotect(r, 4096, PROT_READ | PROT_WRITE) == 0);
    r[1] = 'r';
    CHECK(r[1] == 'r' && q[100] == 'q');
    CHECK(munmap(r, 1UL << 30) == 0);
    CHECK(mprotect(r, 4096, PROT_READ) == -1 && errno == ENOMEM);
    CHECK(mmap(NULL, 0, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) == MAP_FAILED && errno == EINVAL);
    // A file, copied in; and read() into an untouched mmap page.
    int fd = open("/posix-sys.txt", O_RDWR | O_CREAT | O_TRUNC, 0644);
    CHECK(write(fd, "mapped file", 11) == 11);
    char* f = mmap(NULL, 4096, PROT_READ, MAP_PRIVATE, fd, 0);
    CHECK(f != MAP_FAILED && !memcmp(f, "mapped file", 11) && f[11] == 0);
    char* buf = mmap(NULL, 8192, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(pread(fd, buf + 4096, 6, 7) == 4 && !memcmp(buf + 4096, "file", 4));
    CHECK(lseek(fd, 0, SEEK_CUR) == 11);
    CHECK(ftruncate(fd, 6) == 0 && lseek(fd, 0, SEEK_END) == 6);
    close(fd);
    unlink("/posix-sys.txt");

    // ---- clocks
    struct timespec t;
    CHECK(clock_gettime(CLOCK_REALTIME, &t) == 0 && t.tv_sec > 1600000000);
    long long t0 = now_ms();
    struct timespec nap = { 0, 30 * 1000000L };
    CHECK(nanosleep(&nap, NULL) == 0);
    CHECK(now_ms() - t0 >= 30);
    CHECK(usleep(1000) == 0);

    // ---- signals
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_usr1;
    CHECK(sigaction(SIGUSR1, &sa, NULL) == 0);
    errno = 0;
    CHECK(raise(SIGUSR1) == 0 && usr1 == 1 && errno == 0);
    sigset_t set, old;
    sigemptyset(&set);
    sigaddset(&set, SIGUSR1);
    CHECK(sigprocmask(SIG_BLOCK, &set, &old) == 0);
    raise(SIGUSR1);
    CHECK(usr1 == 1);
    sigset_t pend;
    CHECK(sigpending(&pend) == 0 && sigismember(&pend, SIGUSR1));
    CHECK(sigprocmask(SIG_SETMASK, &old, NULL) == 0 && usr1 == 2);
    CHECK(signal(SIGUSR2, SIG_IGN) != SIG_ERR && raise(SIGUSR2) == 0 && usr2 == 0);
    CHECK(signal(SIGUSR2, on_usr2) == SIG_IGN && raise(SIGUSR2) == 0 && usr2 == SIGUSR2);
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_info;
    sa.sa_flags = SA_SIGINFO | SA_RESETHAND;
    sigaction(SIGHUP, &sa, NULL);
    CHECK(raise(SIGHUP) == 0 && info_sig == SIGHUP);
    struct sigaction now;
    CHECK(sigaction(SIGHUP, NULL, &now) == 0 && now.sa_handler == SIG_DFL);
    CHECK(sigaction(SIGKILL, &sa, NULL) == -1 && errno == EINVAL);
    CHECK(kill(99999, SIGUSR1) == -1 && errno == ESRCH);

    // A signal from another program cuts a sleep short.
    char me[16], ms[16];
    snprintf(me, sizeof me, "%d", getpid());
    char* kid[] = { "posix-sys", "signal", me, "50", NULL };
    signal(SIGCHLD, on_chld);
    pid_t pid = spawn_self(kid);
    CHECK(pid > 0);
    t0 = now_ms();
    unsigned left = sleep(10);
    CHECK(left > 0 && usr1 == 3 && now_ms() - t0 < 5000);
    int st;
    CHECK(waitpid(pid, &st, 0) == pid && WEXITSTATUS(st) == 0);
    for (int i = 0; i < 200 && !chld; i++) usleep(1000);
    CHECK(chld == 1);

    // ... and arriving in the middle of a computation leaves it right.
    snprintf(ms, sizeof ms, "%d", 20);
    kid[3] = ms;
    pid = spawn_self(kid);
    double x = 0;
    long long sum = 0;
    for (long i = 0; i < 30000000 && usr1 < 4; i++) {
        x += 0.5;
        sum += i & 7;
    }
    while (usr1 < 4) usleep(1000);
    long n = (long)(x * 2);
    long long want = 0;
    for (long i = 0; i < n; i++) want += i & 7;
    CHECK(usr1 == 4 && sum == want);
    waitpid(pid, &st, 0);

    // kill ends a program that doesn't handle the signal: 128 + signal.
    char* yes[] = { "yes", NULL };
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 1, "/posix-sys.out", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    CHECK(posix_spawnp(&pid, "yes", &fa, NULL, yes, environ) == 0);
    posix_spawn_file_actions_destroy(&fa);
    CHECK(kill(pid, SIGTERM) == 0);
    CHECK(waitpid(pid, &st, 0) == pid && WEXITSTATUS(st) == 128 + SIGTERM);
    unlink("/posix-sys.out");

    // ---- poll, select, O_NONBLOCK, readv/writev
    int fds[2];
    CHECK(pipe(fds) == 0);
    struct pollfd pfd = { fds[0], POLLIN, 0 };
    CHECK(poll(&pfd, 1, 0) == 0);
    t0 = now_ms();
    CHECK(poll(&pfd, 1, 40) == 0 && now_ms() - t0 >= 40);
    fcntl(fds[0], F_SETFL, O_NONBLOCK);
    CHECK((fcntl(fds[0], F_GETFL) & O_NONBLOCK) && read(fds[0], buf, 1) == -1 && errno == EAGAIN);
    struct iovec iov[2] = { { "ab", 2 }, { "cde", 3 } };
    CHECK(writev(fds[1], iov, 2) == 5);
    CHECK(poll(&pfd, 1, -1) == 1 && pfd.revents == POLLIN);
    fd_set rd;
    FD_ZERO(&rd);
    FD_SET(fds[0], &rd);
    struct timeval tv = { 1, 0 };
    CHECK(select(fds[0] + 1, &rd, NULL, NULL, &tv) == 1 && FD_ISSET(fds[0], &rd));
    char a[2], b[8] = { 0 };
    struct iovec in[2] = { { a, 2 }, { b, 8 } };
    CHECK(readv(fds[0], in, 2) == 5 && !memcmp(a, "ab", 2) && !strcmp(b, "cde"));
    close(fds[1]);
    CHECK(poll(&pfd, 1, 1000) == 1 && (pfd.revents & POLLHUP));
    close(fds[0]);

    // ---- TCP, to ourselves through the port forward
    int ls = socket(AF_INET, SOCK_STREAM, 0);
    CHECK(ls >= 0);
    int one = 1;
    CHECK(setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one) == 0);
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_port = htons(7321);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    CHECK(bind(ls, (struct sockaddr*)&addr, sizeof addr) == 0);
    CHECK(listen(ls, 5) == 0);
    socklen_t len = sizeof addr;
    CHECK(getsockname(ls, (struct sockaddr*)&addr, &len) == 0 && ntohs(addr.sin_port) == 7321);
    fcntl(ls, F_SETFL, O_NONBLOCK);
    CHECK(accept(ls, NULL, NULL) == -1 && errno == EAGAIN);
    struct addrinfo hints, *ai = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_socktype = SOCK_STREAM;
    CHECK(getaddrinfo("10.0.2.2", "47321", &hints, &ai) == 0 && ai && ai->ai_family == AF_INET);
    int c = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    CHECK(ai && connect(c, ai->ai_addr, ai->ai_addrlen) == 0);
    freeaddrinfo(ai);
    struct pollfd lp = { ls, POLLIN, 0 };
    CHECK(poll(&lp, 1, 5000) == 1);
    int s = accept(ls, NULL, NULL);
    CHECK(s >= 0);
    CHECK(send(c, "ping", 4, 0) == 4);
    struct pollfd sp = { s, POLLIN, 0 };
    CHECK(poll(&sp, 1, 5000) == 1);
    char got[16] = { 0 };
    CHECK(recv(s, got, sizeof got, 0) == 4 && !strcmp(got, "ping"));
    CHECK(write(s, "pong!", 5) == 5);
    memset(got, 0, sizeof got);
    int k = 0;
    while (k < 5) { int m = read(c, got + k, sizeof got - k); if (m <= 0) break; k += m; }
    CHECK(k == 5 && !strcmp(got, "pong!"));
    CHECK(recv(c, got, 1, MSG_DONTWAIT) == -1 && errno == EAGAIN);
    len = sizeof addr;
    CHECK(getpeername(c, (struct sockaddr*)&addr, &len) == 0 && ntohs(addr.sin_port) == 47321);
    close(s);
    k = 0;
    for (int i = 0; i < 100 && (k = recv(c, got, sizeof got, 0)) != 0; i++) {}
    CHECK(k == 0);
    close(c);
    close(ls);
    CHECK(socket(AF_INET6, SOCK_STREAM, 0) == -1 && errno == EAFNOSUPPORT);
    CHECK(read(-1, got, 1) == -1);

    // ---- addresses
    struct in_addr ia;
    CHECK(inet_pton(AF_INET, "192.168.1.20", &ia) == 1 && ntohl(ia.s_addr) == 0xc0a80114);
    char text[INET_ADDRSTRLEN];
    CHECK(inet_ntop(AF_INET, &ia, text, sizeof text) && !strcmp(text, "192.168.1.20"));
    CHECK(inet_pton(AF_INET, "1.2.3", &ia) == 0 && inet_addr("10.0.0.1") == htonl(0x0a000001));

    // ---- the rest
    struct termios tio;
    CHECK(tcgetattr(1, &tio) == -1 && errno == ENOTTY);
    CHECK(sysconf(_SC_PAGESIZE) == 4096 && sysconf(_SC_NPROCESSORS_ONLN) >= 1);
    struct rlimit rl;
    CHECK(getrlimit(RLIMIT_NOFILE, &rl) == 0 && rl.rlim_cur == 64);
    char* gargv[] = { "prog", "-ab", "-c", "val", "rest", NULL };
    CHECK(getopt(5, gargv, "abc:") == 'a' && getopt(5, gargv, "abc:") == 'b');
    CHECK(getopt(5, gargv, "abc:") == 'c' && !strcmp(optarg, "val") && getopt(5, gargv, "abc:") == -1 && optind == 4);
    struct passwd* pw = getpwuid(getuid());
    CHECK(pw && pw->pw_uid == getuid() && getenv("HOME") && !strcmp(pw->pw_dir, getenv("HOME")));
    CHECK(pw && getpwnam(pw->pw_name) && getpwuid(4242) == NULL);
    CHECK(!strcmp(nl_langinfo(CODESET), "UTF-8"));

    printf("%d failed\n", failures);
    return failures != 0;
}
"#, PROGRAM);
    assert_eq!(status, 0, "tcc failed: {}", printed);
    let (status, printed) = run_program(PROGRAM, "", 30_000);
    assert_eq!((status, printed.as_str()), (0, "0 failed\n"));
    remove_file(SOURCE);
    remove_file(PROGRAM);
}

/// fork, in a tcc-built program: the child carries on with 0 and its own
/// pid, the parent gets the child's pid and its exit status from waitpid;
/// globals, the heap, the stack and mmap memory are copied on write (the
/// child's writes never reach the parent, and the parent's after the fork
/// never reach the child); the kernel writing into a shared page (read()
/// into a buffer) copies it too; descriptors are shared (a pipe); signal
/// handlers carry over; fork + exec; forking from a threaded program;
/// and many forks in a row. Then execve: the program keeps its pid and
/// descriptors, but not close-on-exec ones; it gets the environment
/// given; a failed exec leaves the caller as it was; exec from a program
/// with threads. And socketpair: bytes both ways, and a descriptor passed
/// to the child with sendmsg's SCM_RIGHTS.
fn test_fork() {
    const SOURCE: &str = "/fork.c";
    const PROGRAM: &str = "/fork.elf";
    let (status, printed) = tcc_compile(SOURCE, r#"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <signal.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/wait.h>

static int failures;
#define CHECK(c) do { if (!(c)) { printf("line %d: %s (errno %d)\n", __LINE__, #c, errno); failures++; } } while (0)

static int global = 1;
static char read_into[8192];
static volatile sig_atomic_t usr1;
static void on_usr1(int sig) { usr1 = sig; }

static int status_of(pid_t pid) {
    int st = -1;
    if (waitpid(pid, &st, 0) != pid) return -1;
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static void* spin(void* arg) {
    volatile int* stop = arg;
    while (!*stop) global += 0;
    return NULL;
}

#include <fcntl.h>
#include <sys/socket.h>

// Run by exec: checks what it was given, and exits 0 if all is well.
static int exec_checks(int argc, char** argv) {
    if (argc < 5) return 2;
    if (getpid() != atoi(argv[2])) return 3;
    int keep = atoi(argv[3]), gone = atoi(argv[4]);
    if (fcntl(keep, F_GETFD) != 0) return 4;
    errno = 0;
    if (fcntl(gone, F_GETFD) != -1 || errno != EBADF) return 5;
    const char* v = getenv("FORK_TEST");
    if (!v || strcmp(v, "yes") != 0) return 6;
    if (write(keep, "exec'd", 6) != 6) return 7;
    return 0;
}

static void* sleeper(void* arg) {
    (void)arg;
    while (1) sleep(1);
    return NULL;
}

int main(int argc, char** argv) {
    if (argc > 1 && strcmp(argv[1], "exec") == 0) return exec_checks(argc, argv);
    pid_t me = getpid();
    // The basics, and globals copied on write.
    pid_t pid = fork();
    if (pid == 0) {
        if (getppid() != me || getpid() == me || global != 1) _exit(1);
        global = 2;
        _exit(global == 2 ? 42 : 3);
    }
    CHECK(pid > 0 && pid != me);
    CHECK(status_of(pid) == 42);
    CHECK(global == 1);

    // The heap, the stack and mmap memory, both ways.
    size_t n = 1 << 20;
    unsigned char* heap = malloc(n);
    unsigned char* mapped = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    unsigned char stack[3000];
    CHECK(heap && mapped != MAP_FAILED);
    memset(heap, 'p', n);
    memset(mapped, 'm', n);
    memset(stack, 's', sizeof stack);
    int go[2], done[2];
    CHECK(pipe(go) == 0 && pipe(done) == 0);
    pid = fork();
    if (pid == 0) {
        char c;
        // Wait for the parent to scribble on its copies first.
        if (read(go[0], &c, 1) != 1) _exit(10);
        for (size_t i = 0; i < n; i += 4096) if (heap[i] != 'p' || mapped[i] != 'm') _exit(11);
        if (stack[0] != 's' || stack[sizeof stack - 1] != 's') _exit(12);
        memset(heap, 'c', n);
        memset(mapped, 'd', n);
        memset(stack, 't', sizeof stack);
        for (size_t i = 0; i < n; i += 4096) if (heap[i] != 'c' || mapped[i] != 'd') _exit(13);
        _exit(write(done[1], "x", 1) == 1 ? 0 : 14);
    }
    memset(heap, 'P', n / 2);
    mapped[0] = 'M';
    stack[0] = 'S';
    CHECK(write(go[1], "g", 1) == 1);
    char c;
    CHECK(read(done[0], &c, 1) == 1 && c == 'x');
    CHECK(status_of(pid) == 0);
    CHECK(heap[0] == 'P' && heap[n - 1] == 'p' && mapped[0] == 'M' && mapped[4096] == 'm' && stack[0] == 'S' && stack[1] == 's');

    // The kernel writing into a shared page: read() fills a global the
    // child hasn't touched since the fork.
    int toc[2], top[2];
    CHECK(pipe(toc) == 0 && pipe(top) == 0);
    memset(read_into, '.', sizeof read_into);
    pid = fork();
    if (pid == 0) {
        close(toc[1]);
        close(top[0]);
        ssize_t got = read(toc[0], read_into + 4000, 200);
        if (got != 5 || memcmp(read_into + 4000, "hello", 5) != 0 || read_into[3999] != '.') _exit(20);
        char reply[32];
        int len = snprintf(reply, sizeof reply, "child %d", (int)getpid());
        _exit(write(top[1], reply, len) == len ? 0 : 21);
    }
    close(toc[0]);
    close(top[1]);
    CHECK(write(toc[1], "hello", 5) == 5);
    char reply[64] = {0};
    char expect[64];
    snprintf(expect, sizeof expect, "child %d", (int)pid);
    CHECK(read(top[0], reply, sizeof reply - 1) > 0 && strcmp(reply, expect) == 0);
    CHECK(status_of(pid) == 0);
    CHECK(read_into[4000] == '.');
    // The child's write end is closed with it, so the parent sees the end.
    CHECK(read(top[0], reply, 1) == 0);

    // Signal handlers carry over.
    signal(SIGUSR1, on_usr1);
    pid = fork();
    if (pid == 0) {
        raise(SIGUSR1);
        _exit(usr1 == SIGUSR1 ? 0 : 30);
    }
    CHECK(status_of(pid) == 0);
    CHECK(usr1 == 0);

    // fork + exec, with the child's stdout in a pipe.
    int out[2];
    CHECK(pipe(out) == 0);
    pid = fork();
    if (pid == 0) {
        dup2(out[1], 1);
        close(out[0]);
        close(out[1]);
        execlp("echo", "echo", "from", "exec", (char*)NULL);
        _exit(127);
    }
    close(out[1]);
    char line[64] = {0};
    size_t got = 0;
    ssize_t r;
    while (got < sizeof line - 1 && (r = read(out[0], line + got, sizeof line - 1 - got)) > 0) got += r;
    CHECK(strcmp(line, "from exec\n") == 0);
    CHECK(status_of(pid) == 0);

    // Forking while another thread runs: only the caller goes on in the child.
    volatile int stop = 0;
    pthread_t t;
    CHECK(pthread_create(&t, NULL, spin, (void*)&stop) == 0);
    pid = fork();
    if (pid == 0) _exit(global == 1 ? 50 : 51);
    CHECK(status_of(pid) == 50);
    stop = 1;
    CHECK(pthread_join(t, NULL) == 0);

    // Many forks, all waited for with wait().
    for (int i = 0; i < 20; i++) {
        pid = fork();
        if (pid == 0) {
            heap[i * 4096] = (unsigned char)i;
            _exit(i);
        }
        CHECK(pid > 0);
    }
    int seen = 0, st;
    while ((pid = wait(&st)) > 0) seen |= 1 << WEXITSTATUS(st);
    CHECK(errno == ECHILD && seen == (1 << 20) - 1);
    CHECK(heap[4096] == 'P');

    // socketpair, passing the write end of a pipe to the child.
    int sv[2], via[2];
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0 && pipe(via) == 0);
    char byte;
    errno = 0;
    CHECK(recv(sv[0], &byte, 1, MSG_DONTWAIT) == -1 && errno == EAGAIN);
    pid = fork();
    if (pid == 0) {
        close(sv[0]);
        close(via[0]);
        close(via[1]);  // only the one it's sent remains
        char got[4];
        struct iovec iov = {got, sizeof got};
        char control[CMSG_SPACE(2 * sizeof(int))];
        struct msghdr m = {0};
        m.msg_iov = &iov;
        m.msg_iovlen = 1;
        m.msg_control = control;
        m.msg_controllen = sizeof control;
        if (recvmsg(sv[1], &m, 0) != 4 || memcmp(got, "pipe", 4) != 0) _exit(60);
        struct cmsghdr* c = CMSG_FIRSTHDR(&m);
        if (!c || c->cmsg_type != SCM_RIGHTS || c->cmsg_len != CMSG_LEN(sizeof(int)) || (m.msg_flags & MSG_CTRUNC)) _exit(61);
        int fd;
        memcpy(&fd, CMSG_DATA(c), sizeof fd);
        if (write(fd, "via fd", 6) != 6) _exit(62);
        if (send(sv[1], "pong", 4, 0) != 4) _exit(63);
        _exit(0);
    }
    close(sv[1]);
    {
        struct iovec iov = {"pipe", 4};
        char control[CMSG_SPACE(sizeof(int))];
        struct msghdr m = {0};
        m.msg_iov = &iov;
        m.msg_iovlen = 1;
        m.msg_control = control;
        m.msg_controllen = sizeof control;
        struct cmsghdr* c = CMSG_FIRSTHDR(&m);
        c->cmsg_level = SOL_SOCKET;
        c->cmsg_type = SCM_RIGHTS;
        c->cmsg_len = CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(c), &via[1], sizeof(int));
        CHECK(sendmsg(sv[0], &m, 0) == 4);
    }
    close(via[1]);
    char said[16] = {0};
    CHECK(read(via[0], said, sizeof said - 1) == 6 && strcmp(said, "via fd") == 0);
    memset(said, 0, sizeof said);
    CHECK(recv(sv[0], said, sizeof said - 1, 0) == 4 && strcmp(said, "pong") == 0);
    CHECK(status_of(pid) == 0);
    // Every write end is gone with the child: the end of both.
    CHECK(read(via[0], said, 1) == 0 && read(sv[0], said, 1) == 0);
    close(via[0]);
    close(sv[0]);

    // execve, with and without other threads in the child.
    for (int threaded = 0; threaded < 2; threaded++) {
        int keep[2], gone[2];
        CHECK(pipe(keep) == 0 && pipe2(gone, O_CLOEXEC) == 0);
        CHECK(fcntl(gone[1], F_GETFD) == FD_CLOEXEC && fcntl(keep[1], F_GETFD) == 0);
        pid = fork();
        if (pid == 0) {
            if (threaded) {
                pthread_t th;
                if (pthread_create(&th, NULL, sleeper, NULL) != 0) _exit(90);
            }
            // A failed exec changes nothing.
            errno = 0;
            if (execl("/no/such/program", "x", (char*)NULL) != -1 || errno != ENOENT) _exit(91);
            char spid[16], skeep[16], sgone[16];
            snprintf(spid, sizeof spid, "%d", (int)getpid());
            snprintf(skeep, sizeof skeep, "%d", keep[1]);
            snprintf(sgone, sizeof sgone, "%d", gone[1]);
            char* args[] = {"fork", "exec", spid, skeep, sgone, NULL};
            char* env[] = {"FORK_TEST=yes", NULL};
            execve("/fork.elf", args, env);
            _exit(92);
        }
        close(keep[1]);
        close(gone[1]);
        char said[16] = {0};
        CHECK(read(keep[0], said, sizeof said - 1) == 6 && strcmp(said, "exec'd") == 0);
        int code = status_of(pid);
        if (code != 0) printf("exec (threaded %d) exited %d\n", threaded, code);
        CHECK(code == 0);
        // The close-on-exec end was closed by the exec, the other at exit.
        CHECK(read(gone[0], said, 1) == 0 && read(keep[0], said, 1) == 0);
        close(keep[0]);
        close(gone[0]);
    }

    printf("%d failed\n", failures);
    return failures != 0;
}
"#, PROGRAM);
    assert_eq!(status, 0, "tcc failed: {}", printed);
    let (status, printed) = run_program(PROGRAM, "", 60_000);
    assert_eq!((status, printed.as_str()), (0, "0 failed\n"));
    remove_file(SOURCE);
    remove_file(PROGRAM);
}

/// /bin/sh (dash, ports/dash) runs a script: variables, arithmetic,
/// functions, loops, command substitution, pipelines of /bin programs,
/// redirections, cd, PATH lookup of extension-less names, nested sh -c,
/// here-documents, subshells, background jobs and wait, read, traps.
/// Then the libc's system() and popen(), which run commands with it.
fn test_dash() {
    const SH: &str = "/bin/sh.elf.b64";
    const SCRIPT: &str = "/dash-test.sh";
    assert!(read_file(SH).is_some(), "no {} on the disk: run `make disk`", SH);
    write_file(SCRIPT, r#"echo start
x=5; y=$((x * 3)); echo "arith $y"
f() { echo "func $1"; return 3; }
f arg; echo "status $?"
for i in 1 2 3; do printf '%s,' $i; done; echo
echo "sub $(echo inner | cat)"
echo piped | cat | cat
echo redirected > /dash-out.txt; cat < /dash-out.txt
echo appended >> /dash-out.txt; cat /dash-out.txt
cd /bin && pwd; cd /
[ -x /bin/echo ] && echo "found echo"
command -v cat
sh -c 'exit 7'; echo "nested $?"
case abc in a*) echo "case ok";; esac
cat <<EOF
here $x
EOF
(echo subshell; exit 4); echo "sub status $?"
true & wait $!; echo "bg $?"
while read line; do echo "got $line"; done <<EOF
a
b
EOF
trap 'echo trapped' EXIT
"#);
    let (status, printed) = run_program(SH, SCRIPT, 60_000);
    assert_eq!((status, printed.as_str()), (0, "start\narith 15\nfunc arg\nstatus 3\n1,2,3,\nsub inner\npiped\nredirected\nredirected\nappended\n/bin\nfound echo\n/bin/cat\nnested 7\ncase ok\nhere 5\nsubshell\nsub status 4\nbg 0\ngot a\ngot b\ntrapped\n"));
    remove_file(SCRIPT);
    remove_file("/dash-out.txt");

    const SOURCE: &str = "/system.c";
    const PROGRAM: &str = "/system.elf";
    let (status, printed) = tcc_compile(SOURCE, r#"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>

int main(void) {
    int failures = 0;
    if (system(NULL) != 1) { printf("no shell\n"); failures++; }
    int st = system("exit 5");
    if (!WIFEXITED(st) || WEXITSTATUS(st) != 5) { printf("system: %d\n", st); failures++; }
    FILE* f = popen("echo one; echo two | cat", "r");
    char buf[64] = {0};
    size_t n = f ? fread(buf, 1, sizeof buf - 1, f) : 0;
    if (!f || n != 8 || strcmp(buf, "one\ntwo\n") != 0) { printf("popen r: '%s'\n", buf); failures++; }
    if (f && pclose(f) != 0) { printf("pclose r\n"); failures++; }
    f = popen("cat > /popen.txt", "w");
    if (!f || fputs("written\n", f) < 0 || pclose(f) != 0) { printf("popen w\n"); failures++; }
    f = fopen("/popen.txt", "r");
    if (!f || !fgets(buf, sizeof buf, f) || strcmp(buf, "written\n") != 0) { printf("popen w: '%s'\n", buf); failures++; }
    if (f) fclose(f);
    remove("/popen.txt");
    printf("%d failed\n", failures);
    return failures != 0;
}
"#, PROGRAM);
    assert_eq!(status, 0, "tcc failed: {}", printed);
    let (status, printed) = run_program(PROGRAM, "", 30_000);
    assert_eq!((status, printed.as_str()), (0, "0 failed\n"));
    remove_file(SOURCE);
    remove_file(PROGRAM);
}

/// Timers, in a tcc-built program: alarm sends SIGALRM (and says what was
/// left on the last one), a cancelled alarm never comes, setitimer repeats,
/// getitimer counts down, an unhandled SIGALRM ends the program (142),
/// POSIX timers with their own signal and TIMER_ABSTIME, SIGEV_NONE
/// counts down quietly, and fork's child has none of its parent's timers.
fn test_timers() {
    const SOURCE: &str = "/timers.c";
    const PROGRAM: &str = "/timers.elf";
    let (status, printed) = tcc_compile(SOURCE, r#"
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <signal.h>
#include <time.h>
#include <sys/time.h>
#include <sys/wait.h>

static int failures;
#define CHECK(c) do { if (!(c)) { printf("line %d: %s (errno %d)\n", __LINE__, #c, errno); failures++; } } while (0)

static volatile sig_atomic_t alarms, usr1;
static void on_alarm(int sig) { (void)sig; alarms++; }
static void on_usr1(int sig) { (void)sig; usr1++; }

int main(int argc, char** argv) {
    if (argc > 1) {  // unhandled SIGALRM
        alarm(1);
        pause();
        return 0;
    }
    signal(SIGALRM, on_alarm);
    signal(SIGUSR1, on_usr1);

    CHECK(alarm(5) == 0);
    CHECK(alarm(1) == 5);
    pause();
    CHECK(alarms == 1);
    CHECK(alarm(0) == 0);

    alarm(1);
    CHECK(alarm(0) == 1);
    usleep(1300000);
    CHECK(alarms == 1);

    // Interrupts sleep.
    alarm(1);
    CHECK(sleep(10) > 0);
    CHECK(alarms == 2);

    struct itimerval it = {{0, 100000}, {0, 100000}}, got;
    CHECK(setitimer(ITIMER_REAL, &it, NULL) == 0);
    CHECK(getitimer(ITIMER_REAL, &got) == 0);
    CHECK(got.it_interval.tv_usec == 100000 && got.it_value.tv_sec == 0 && got.it_value.tv_usec > 0);
    while (alarms < 7) pause();
    memset(&it, 0, sizeof it);
    CHECK(setitimer(ITIMER_REAL, &it, &got) == 0);
    CHECK(got.it_interval.tv_usec == 100000);
    int now = alarms;
    usleep(300000);
    CHECK(alarms == now);
    CHECK(setitimer(ITIMER_PROF, &it, NULL) == -1 && errno == EINVAL);

    timer_t t, quiet;
    struct sigevent ev = {0};
    ev.sigev_notify = SIGEV_SIGNAL;
    ev.sigev_signo = SIGUSR1;
    CHECK(timer_create(CLOCK_MONOTONIC, &ev, &t) == 0);
    struct itimerspec spec = {{0, 0}, {0, 0}}, left;
    clock_gettime(CLOCK_MONOTONIC, &spec.it_value);
    spec.it_value.tv_nsec += 200000000;
    if (spec.it_value.tv_nsec >= 1000000000) { spec.it_value.tv_sec++; spec.it_value.tv_nsec -= 1000000000; }
    CHECK(timer_settime(t, TIMER_ABSTIME, &spec, NULL) == 0);
    CHECK(timer_gettime(t, &left) == 0 && left.it_value.tv_sec == 0 && left.it_value.tv_nsec > 0);
    while (!usr1) pause();
    CHECK(usr1 == 1 && alarms == now);
    CHECK(timer_gettime(t, &left) == 0 && left.it_value.tv_sec == 0 && left.it_value.tv_nsec == 0);
    CHECK(timer_delete(t) == 0);
    CHECK(timer_delete(t) == -1 && errno == EINVAL);

    ev.sigev_notify = SIGEV_NONE;
    CHECK(timer_create(CLOCK_REALTIME, &ev, &quiet) == 0);
    struct itimerspec ten = {{0, 0}, {10, 0}};
    CHECK(timer_settime(quiet, 0, &ten, NULL) == 0);
    CHECK(timer_gettime(quiet, &left) == 0 && left.it_value.tv_sec == 9);
    ev.sigev_notify = SIGEV_THREAD;
    CHECK(timer_create(CLOCK_REALTIME, &ev, &t) == -1 && errno == ENOTSUP);

    alarm(30);
    pid_t pid = fork();
    if (pid == 0) _exit(alarm(0) == 0 && timer_gettime(quiet, &left) == 0 && left.it_value.tv_sec == 0 ? 0 : 1);
    int st = -1;
    CHECK(waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0);
    CHECK(alarm(0) > 25);

    printf("%d failed\n", failures);
    return failures != 0;
}
"#, PROGRAM);
    assert_eq!(status, 0, "tcc failed: {}", printed);
    let (status, printed) = run_program(PROGRAM, "", 30_000);
    assert_eq!((status, printed.as_str()), (0, "0 failed\n"));
    let (status, _) = run_program(PROGRAM, "unhandled", 10_000);
    assert_eq!(status, 128 + 14);
    remove_file(SOURCE);
    remove_file(PROGRAM);
}

/// pthreads, in a tcc-built program: a mutex-guarded counter across 8
/// threads, condition variables, recursive/errorcheck/timed mutexes, join
/// results, detached threads freeing their memory, keys and destructors,
/// once, rwlocks, barriers, semaphores, per-thread errno and signal
/// masks, pthread_kill; and that exit() or a crash in a worker ends the
/// whole program.
fn test_pthreads() {
    const SOURCE: &str = "/pthreads.c";
    const PROGRAM: &str = "/pthreads.elf";
    let (status, printed) = tcc_compile(SOURCE, r#"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <signal.h>
#include <pthread.h>
#include <semaphore.h>
#include <spawn.h>
#include <sys/wait.h>
#include <sys.h>

static int failures;
static pthread_mutex_t report = PTHREAD_MUTEX_INITIALIZER;
#define CHECK(c) do { if (!(c)) { pthread_mutex_lock(&report); printf("line %d: %s (errno %d)\n", __LINE__, #c, errno); failures++; pthread_mutex_unlock(&report); } } while (0)

static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
static long counter;
static void* add(void* arg) {
    for (int i = 0; i < 20000; i++) {
        pthread_mutex_lock(&m);
        counter++;
        pthread_mutex_unlock(&m);
    }
    return arg;
}

// A queue of 100 numbers, from a producer to two consumers.
static pthread_mutex_t qm = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t qc = PTHREAD_COND_INITIALIZER;
static int queue[100], head, tail, done;
static long consumed;
static void* consume(void* arg) {
    for (;;) {
        pthread_mutex_lock(&qm);
        while (head == tail && !done) pthread_cond_wait(&qc, &qm);
        if (head == tail && done) { pthread_mutex_unlock(&qm); return NULL; }
        consumed += queue[head++ % 100];
        pthread_mutex_unlock(&qm);
    }
}

static pthread_key_t key;
static int destroyed;
static void destroy(void* v) { pthread_mutex_lock(&report); destroyed += (int)(long)v; pthread_mutex_unlock(&report); }
static void* keyed(void* arg) {
    CHECK(pthread_getspecific(key) == NULL);
    pthread_setspecific(key, arg);
    CHECK(pthread_getspecific(key) == arg);
    return NULL;
}

static pthread_once_t once = PTHREAD_ONCE_INIT;
static int inits;
static void init_once(void) { usleep(10000); inits++; }
static void* call_once(void* arg) { pthread_once(&once, init_once); CHECK(inits == 1); return arg; }

static void* own_errno(void* arg) {
    errno = (int)(long)arg;
    usleep(20000);
    CHECK(errno == (int)(long)arg);
    return NULL;
}

static sem_t sem;
static void* detached(void* arg) { sem_post(&sem); return arg; }

static pthread_barrier_t barrier;
static int serial;
static void* at_barrier(void* arg) {
    if (pthread_barrier_wait(&barrier) == PTHREAD_BARRIER_SERIAL_THREAD) serial++;
    return arg;
}

static volatile int usr1_tid;
static void on_usr1(int sig) { usr1_tid = gettid(); }
static volatile int stop;
static void* spin(void* arg) {
    sigset_t s;
    sigemptyset(&s);
    sigaddset(&s, SIGUSR1);
    if (arg) pthread_sigmask(SIG_BLOCK, &s, NULL);
    while (!stop) sched_yield();
    return NULL;
}

static void* exit_42(void* arg) { usleep(10000); exit(42); }
static void* crash(void* arg) { usleep(10000); *(volatile int*)8 = 1; return NULL; }

static int run_self(char* mode) {
    char* argv[] = { "pthreads", mode, NULL };
    pid_t pid;
    int st;
    if (posix_spawn(&pid, "/pthreads", NULL, NULL, argv, environ)) return -1;
    if (waitpid(pid, &st, 0) != pid) return -1;
    return WEXITSTATUS(st);
}

int main(int argc, char** argv) {
    pthread_t t[8];
    if (argc > 1) {
        // A worker ends the whole program; main would carry on for ever.
        pthread_create(&t[0], NULL, !strcmp(argv[1], "exit") ? exit_42 : crash, NULL);
        for (;;) sleep(1);
    }

    for (long i = 0; i < 8; i++) CHECK(pthread_create(&t[i], NULL, add, (void*)i) == 0);
    for (long i = 0; i < 8; i++) {
        void* r;
        CHECK(pthread_join(t[i], &r) == 0 && r == (void*)i);
    }
    CHECK(counter == 8 * 20000);

    pthread_create(&t[0], NULL, consume, NULL);
    pthread_create(&t[1], NULL, consume, NULL);
    long want = 0;
    for (int i = 1; i <= 100; i++) {
        pthread_mutex_lock(&qm);
        queue[tail++ % 100] = i;
        want += i;
        pthread_cond_signal(&qc);
        pthread_mutex_unlock(&qm);
    }
    pthread_mutex_lock(&qm);
    done = 1;
    pthread_cond_broadcast(&qc);
    pthread_mutex_unlock(&qm);
    pthread_join(t[0], NULL);
    pthread_join(t[1], NULL);
    CHECK(consumed == want);

    pthread_mutexattr_t ma;
    pthread_mutexattr_init(&ma);
    pthread_mutexattr_settype(&ma, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_t rm;
    pthread_mutex_init(&rm, &ma);
    CHECK(pthread_mutex_lock(&rm) == 0 && pthread_mutex_lock(&rm) == 0 && pthread_mutex_unlock(&rm) == 0 && pthread_mutex_unlock(&rm) == 0);
    CHECK(pthread_mutex_unlock(&rm) == EPERM);
    pthread_mutexattr_settype(&ma, PTHREAD_MUTEX_ERRORCHECK);
    pthread_mutex_t em;
    pthread_mutex_init(&em, &ma);
    CHECK(pthread_mutex_lock(&em) == 0 && pthread_mutex_lock(&em) == EDEADLK);
    pthread_mutex_unlock(&em);
    pthread_mutex_lock(&m);
    CHECK(pthread_mutex_trylock(&m) == EBUSY);
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_nsec += 30 * 1000000;
    if (ts.tv_nsec >= 1000000000) ts.tv_sec++, ts.tv_nsec -= 1000000000;
    CHECK(pthread_mutex_timedlock(&m, &ts) == ETIMEDOUT);
    CHECK(pthread_cond_timedwait(&qc, &m, &ts) == ETIMEDOUT);
    pthread_mutex_unlock(&m);

    CHECK(pthread_key_create(&key, destroy) == 0);
    for (long i = 0; i < 4; i++) pthread_create(&t[i], NULL, keyed, (void*)(i + 1));
    for (int i = 0; i < 4; i++) pthread_join(t[i], NULL);
    CHECK(destroyed == 1 + 2 + 3 + 4);

    for (long i = 0; i < 4; i++) pthread_create(&t[i], NULL, call_once, NULL);
    for (int i = 0; i < 4; i++) pthread_join(t[i], NULL);
    CHECK(inits == 1);

    errno = 3;
    for (long i = 0; i < 4; i++) pthread_create(&t[i], NULL, own_errno, (void*)(i + 50));
    for (int i = 0; i < 4; i++) pthread_join(t[i], NULL);
    CHECK(errno == 3);

    // Detached threads give their memory back.
    sem_init(&sem, 0, 0);
    long before = (long)mem_free();
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    for (int i = 0; i < 40; i++) {
        pthread_t d;
        CHECK(pthread_create(&d, &a, detached, NULL) == 0);
        CHECK(sem_wait(&sem) == 0);
    }
    usleep(50000);
    long after = (long)mem_free();
    CHECK(before - after < 1024 * 1024);
    CHECK(sem_trywait(&sem) == -1 && errno == EAGAIN);

    pthread_barrier_init(&barrier, NULL, 4);
    for (long i = 0; i < 4; i++) pthread_create(&t[i], NULL, at_barrier, NULL);
    for (int i = 0; i < 4; i++) pthread_join(t[i], NULL);
    CHECK(serial == 1);

    pthread_rwlock_t rw = PTHREAD_RWLOCK_INITIALIZER;
    CHECK(pthread_rwlock_rdlock(&rw) == 0 && pthread_rwlock_rdlock(&rw) == 0);
    CHECK(pthread_rwlock_trywrlock(&rw) == EBUSY);
    pthread_rwlock_unlock(&rw);
    pthread_rwlock_unlock(&rw);
    CHECK(pthread_rwlock_wrlock(&rw) == 0 && pthread_rwlock_tryrdlock(&rw) == EBUSY);
    pthread_rwlock_unlock(&rw);

    // A signal to one thread, and one the others block reaching the one that doesn't.
    signal(SIGUSR1, on_usr1);
    pthread_create(&t[0], NULL, spin, NULL);
    usleep(10000);
    CHECK(pthread_kill(t[0], SIGUSR1) == 0);
    for (int i = 0; i < 200 && !usr1_tid; i++) usleep(1000);
    CHECK(usr1_tid == pthread_gettid_np(t[0]));
    usr1_tid = 0;
    sigset_t s;
    sigemptyset(&s);
    sigaddset(&s, SIGUSR1);
    pthread_sigmask(SIG_BLOCK, &s, NULL);
    kill(getpid(), SIGUSR1);
    for (int i = 0; i < 200 && !usr1_tid; i++) usleep(1000);
    CHECK(usr1_tid == pthread_gettid_np(t[0]));
    pthread_sigmask(SIG_UNBLOCK, &s, NULL);
    stop = 1;
    pthread_join(t[0], NULL);
    CHECK(pthread_self() == pthread_self() && gettid() == getpid());

    CHECK(run_self("exit") == 42);
    CHECK(run_self("crash") == 139);

    printf("%d failed\n", failures);
    return failures != 0;
}
"#, PROGRAM);
    assert_eq!(status, 0, "tcc failed: {}", printed);
    let (status, printed) = run_program(PROGRAM, "", 60_000);
    assert_eq!((status, printed.as_str()), (0, "0 failed\n"));
    remove_file(SOURCE);
    remove_file(PROGRAM);
}

/// The C library pieces software ported to KOS (BEAM first) needed: the
/// scanf family, more of libm, wide characters, sigwait, and the calls
/// KOS can't do failing with the right errno rather than being missing.
fn test_libc_for_ports() {
    const SOURCE: &str = "/libc_ports.c";
    const PROGRAM: &str = "/libc_ports.elf";
    let (status, printed) = tcc_compile(SOURCE, r#"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <math.h>
#include <time.h>
#include <wchar.h>
#include <signal.h>
#include <pthread.h>
#include <unistd.h>
#include <dirent.h>
#include <utime.h>
#include <stdarg.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <spawn.h>
#include <sys/wait.h>
#include <syslog.h>
#include <sys/stat.h>
#include <fcntl.h>

static int failures;
#define CHECK(c) do { if (!(c)) { printf("line %d: %s (errno %d)\n", __LINE__, #c, errno); failures++; } } while (0)
#define NEAR(a, b) (fabs((a) - (b)) <= 1e-14 * fabs(b) + 1e-300)

static int fmt(char* buf, const char* f, ...) {
    va_list ap;
    va_start(ap, f);
    int n = vsprintf(buf, f, ap);
    va_end(ap);
    return n;
}

static int run_self(char* mode) {
    char* argv[] = { "libc_ports", mode, NULL };
    pid_t pid;
    int st;
    if (posix_spawn(&pid, "/libc_ports", NULL, NULL, argv, environ)) return -1;
    if (waitpid(pid, &st, 0) != pid) return -1;
    return WEXITSTATUS(st);
}

static void* send_usr2(void* arg) {
    (void)arg;
    usleep(20000);
    kill(getpid(), SIGUSR2);
    return NULL;
}

int main(int argc, char** argv) {
    if (argc > 1) {
        // A blocked signal with no handler waits, pending; unblocking it
        // then does its default action (SIGTERM: ending with 143).
        sigset_t term, pending;
        sigemptyset(&term);
        sigaddset(&term, SIGTERM);
        sigprocmask(SIG_BLOCK, &term, NULL);
        raise(SIGTERM);
        sigpending(&pending);
        if (!sigismember(&pending, SIGTERM)) return 1;
        sigprocmask(SIG_UNBLOCK, &term, NULL);
        return 2;
    }

    // scanf
    int a = 0, n = 0; unsigned x = 0; double d = 0; char s[16], t[16]; long long q = 0;
    CHECK(sscanf("  -42 0x1f 3.5e2 hello  abc:xyz 123456789012", "%d %x %lf %15s %[a-z]:%*s %lld%n", &a, &x, &d, s, t, &q, &n) == 6);
    CHECK(a == -42 && x == 0x1f && d == 350 && !strcmp(s, "hello") && !strcmp(t, "abc") && q == 123456789012LL && n == 44);
    CHECK(sscanf("", "%d", &a) == EOF && sscanf("abc", "%d", &a) == 0);
    FILE* f = fopen("/libc_ports.txt", "w");
    fputs("7 seven\n", f);
    fclose(f);
    f = fopen("/libc_ports.txt", "r");
    CHECK(fscanf(f, "%d %15s", &a, s) == 2 && a == 7 && !strcmp(s, "seven"));
    CHECK(fscanf(f, "%d", &a) == EOF);
    fclose(f);

    // libm
    CHECK(NEAR(sinh(1.0), 1.1752011936438014) && NEAR(cosh(1.0), 1.5430806348152437) && NEAR(tanh(0.5), 0.46211715726000974));
    CHECK(NEAR(asinh(1.0), 0.88137358701954305) && NEAR(acosh(2.0), 1.3169578969248166) && NEAR(atanh(0.5), 0.54930614433405489));
    CHECK(NEAR(erf(0.5), 0.52049987781304654) && NEAR(erfc(3.0), 2.2090496998585441e-05) && NEAR(erfc(10.0), 2.0884875837625447e-45));
    CHECK(NEAR(expm1(1e-10), 1.00000000005e-10) && NEAR(log1p(1e-10), 9.9999999995e-11) && NEAR(cbrt(-27.0), -3.0));
    CHECK(lround(2.5) == 3 && lround(-2.5) == -3 && sqrtf(2.0f) == (float)sqrt(2.0));

    // wide characters
    const char* text = "h\xc3\xa9llo \xe4\xb8\x96\xe7\x95\x8c";   // "héllo 世界"
    wchar_t w[16];
    char back[32];
    CHECK(mbstowcs(w, text, 16) == 8 && w[1] == 0xe9 && w[6] == 0x4e16);
    CHECK(wcstombs(back, w, sizeof back) == strlen(text) && !strcmp(back, text));
    CHECK(wcswidth(w, 8) == 10 && wcwidth(0x301) == 0 && wcwidth(L'\t') == -1);
    CHECK(mbtowc(w, "\xc0\x80", 2) == -1 && errno == EILSEQ);

    // sigwait: a signal this program raises, and one from another thread
    sigset_t set;
    int sig = 0;
    sigemptyset(&set);
    sigaddset(&set, SIGUSR1);
    sigaddset(&set, SIGUSR2);
    pthread_sigmask(SIG_BLOCK, &set, NULL);
    raise(SIGUSR1);
    CHECK(sigwait(&set, &sig) == 0 && sig == SIGUSR1);
    pthread_t th;
    pthread_create(&th, NULL, send_usr2, NULL);
    CHECK(sigwait(&set, &sig) == 0 && sig == SIGUSR2);
    pthread_join(th, NULL);

    CHECK(run_self("unblock") == 143);

    // What KOS can't do fails with the right errno.
    errno = 0;
    CHECK(utime("/libc_ports.txt", NULL) == -1 && errno == ENOTSUP);
    CHECK(utime("/no/such/file", NULL) == -1 && errno == ENOENT);
    DIR* dir = opendir("/");
    CHECK(dir && dirfd(dir) == -1 && errno == ENOTSUP);
    CHECK(mkfifo("/libc_ports.fifo", 0644) == -1 && errno == ENOTSUP);
    // The two program cores QEMU gives programs, for erts' schedulers.
    CHECK(sysconf(_SC_NPROCESSORS_ONLN) == 2);

    // Big alignments (erts asks for 256 KiB-aligned carriers).
    void* big = NULL;
    CHECK(posix_memalign(&big, 262144, 100000) == 0 && ((unsigned long)big & 262143) == 0);
    memset(big, 7, 100000);
    CHECK(mem_size(big) == 100000);
    char* grown = realloc(big, 200000);
    CHECK(grown && grown[99999] == 7);
    free(grown);
    void* page = aligned_alloc(4096, 10);
    CHECK(page && ((unsigned long)page & 4095) == 0);
    free(page);
    CHECK(posix_memalign(&big, 24, 8) == EINVAL);

    // open's errors say why (they used to come out as EIO).
    CHECK(open("/no/such/file", O_RDONLY) == -1 && errno == ENOENT);
    int made = open("/libc_ports.excl", O_WRONLY | O_CREAT, 0644);
    CHECK(made >= 0);
    close(made);
    CHECK(open("/libc_ports.excl", O_WRONLY | O_CREAT | O_EXCL, 0644) == -1 && errno == EEXIST);
    remove("/libc_ports.excl");

    // /dev/null: writes vanish, reads end at once.
    int null = open("/dev/null", O_RDWR);
    char nb[4];
    CHECK(null >= 0 && write(null, "abc", 3) == 3 && read(null, nb, sizeof nb) == 0);
    close(null);
    closedir(dir);
    int sock = socket(AF_INET, SOCK_DGRAM, 0);
    struct ip_mreq mreq;
    memset(&mreq, 0, sizeof mreq);
    CHECK(setsockopt(sock, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof mreq) == -1 && errno == ENOPROTOOPT);
    CHECK(setsockopt(sock, IPPROTO_IP, IP_TTL, &a, sizeof a) == 0);
    char control[64], byte = 1;
    struct iovec iov = { &byte, 1 };
    struct msghdr msg;
    memset(&msg, 0, sizeof msg);
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = control;
    msg.msg_controllen = sizeof control;
    CHECK(sendmsg(sock, &msg, 0) == -1 && errno == EOPNOTSUPP);
    close(sock);

    // Small additions.
    char name[IF_NAMESIZE];
    CHECK(if_nametoindex("eth0") == 1 && if_nametoindex("wlan9") == 0 && !strcmp(if_indextoname(1, name), "eth0"));
    struct if_nameindex* ifs = if_nameindex();
    CHECK(ifs && ifs[0].if_index == 1 && ifs[1].if_index == 2 && !strcmp(ifs[1].if_name, "lo") && ifs[2].if_index == 0);
    CHECK(if_nametoindex("lo") == 2);
    // realpath: absolute and tidy, for files that exist; st_ino tells
    // files apart and is the same however a file is named (and by fstat).
    char real[4096];
    CHECK(realpath("/bin/../bin/./tcc.elf.b64", real) && !strcmp(real, "/bin/tcc.elf.b64"));
    errno = 0;
    CHECK(!realpath("/no/such/file", real) && errno == ENOENT);
    char* fresh = realpath("/", NULL);
    CHECK(fresh && !strcmp(fresh, "/"));
    free(fresh);
    struct stat st1, st2, st3;
    CHECK(stat("/bin/tcc.elf.b64", &st1) == 0 && stat("/bin//./tcc.elf.b64", &st2) == 0 && stat("/.kos/lib/libc.dylib", &st3) == 0);
    CHECK(st1.st_ino != 0 && st1.st_ino == st2.st_ino && st1.st_dev == st2.st_dev && st1.st_ino != st3.st_ino);
    int same = open("/bin/tcc.elf.b64", O_RDONLY);
    CHECK(same >= 0 && fstat(same, &st2) == 0 && st2.st_ino == st1.st_ino && st2.st_dev == st1.st_dev);
    close(same);
    if_freenameindex(ifs);
    time_t zero = 0;
    struct tm tm;
    CHECK(!strcmp(asctime(gmtime_r(&zero, &tm)), "Thu Jan  1 00:00:00 1970\n") && strlen(ctime(&zero)) == 25);
    char buf[32];
    CHECK(fmt(buf, "%d-%s", 5, "x") == 3 && !strcmp(buf, "5-x"));
    // syslog writes to stderr: below the mask, nothing.
    openlog("libc_ports", LOG_PID, LOG_USER);
    CHECK(setlogmask(LOG_UPTO(LOG_ERR)) == 0xff);
    syslog(LOG_INFO, "not shown");
    closelog();

    remove("/libc_ports.txt");
    printf("%d failed\n", failures);
    return failures != 0;
}
"#, PROGRAM);
    assert_eq!(status, 0, "tcc failed: {}", printed);
    let (status, printed) = run_program(PROGRAM, "", 30_000);
    assert_eq!((status, printed.as_str()), (0, "0 failed\n"));
    remove_file(SOURCE);
    remove_file(PROGRAM);
}

/// regex.h (musl's TRE, userspace/libc/regex): extended and basic syntax,
/// submatches, REG_ICASE, classes, back references, REG_NEWLINE, UTF-8
/// and error messages, compiled by tcc on KOS.
fn test_regex() {
    const SOURCE: &str = "/regex.c";
    const PROGRAM: &str = "/regex.elf";
    let (status, printed) = tcc_compile(SOURCE, r#"
#include <stdio.h>
#include <string.h>
#include <regex.h>

static int failures;
#define CHECK(c) do { if (!(c)) { printf("line %d: %s\n", __LINE__, #c); failures++; } } while (0)

static int matches(const char* pattern, int flags, const char* text) {
    regex_t re;
    if (regcomp(&re, pattern, flags | REG_NOSUB)) return -1;
    int r = regexec(&re, text, 0, 0, 0) == 0;
    regfree(&re);
    return r;
}

int main(void) {
    regex_t re;
    regmatch_t m[3];
    CHECK(regcomp(&re, "([a-z]+)@([a-z]+)\\.com", REG_EXTENDED) == 0 && re.re_nsub == 2);
    CHECK(regexec(&re, "mail bob@kos.com now", 3, m, 0) == 0);
    CHECK(m[0].rm_so == 5 && m[0].rm_eo == 16 && m[1].rm_so == 5 && m[1].rm_eo == 8 && m[2].rm_so == 9 && m[2].rm_eo == 12);
    CHECK(regexec(&re, "nobody here", 0, 0, 0) == REG_NOMATCH);
    regfree(&re);

    CHECK(matches("^KOS$", REG_EXTENDED | REG_ICASE, "kos") == 1);
    CHECK(matches("^[[:digit:]]{3}-[[:alpha:]]+$", REG_EXTENDED, "123-abc") == 1);
    CHECK(matches("^[[:digit:]]{3}$", REG_EXTENDED, "12a") == 0);
    CHECK(matches("\\(ab\\)c\\1", 0, "xabcab") == 1);
    CHECK(matches("a\\{2,3\\}", 0, "caab") == 1 && matches("^a\\{2,3\\}$", 0, "a") == 0);
    CHECK(matches("^two$", REG_EXTENDED | REG_NEWLINE, "one\ntwo\nthree") == 1);
    CHECK(matches("^two$", REG_EXTENDED, "one\ntwo\nthree") == 0);
    CHECK(matches("^caf.$", REG_EXTENDED, "caf\xc3\xa9") == 1);
    CHECK(matches("^[[:alpha:]]+$", REG_EXTENDED, "na\xc3\xafve") == 1);

    char msg[64];
    int e = regcomp(&re, "(unclosed", REG_EXTENDED);
    CHECK(e == REG_EPAREN);
    CHECK(regerror(e, &re, msg, sizeof msg) > 1 && !strcmp(msg, "Missing ')'"));
    printf("%s\n", failures ? "failed" : "regex ok");
    return failures != 0;
}
"#, PROGRAM);
    assert_eq!(status, 0, "tcc said:\n{}", printed);
    let (status, printed) = run_program(PROGRAM, "", 20_000);
    assert_eq!((status, printed.as_str()), (0, "regex ok\n"));
    remove_file(SOURCE);
    remove_file(PROGRAM);
}

/// The Terminal window's copy of the console follows the ANSI escape codes
/// libc's terminfo describes (Erlang's line editing uses them): carriage
/// return, cursor left/right/up/down, erase to the end of the line, insert
/// and delete characters, and ignored colours.
fn test_terminal_follows_escape_codes() {
    let (lines, row, col) = crate::ui::console::render(concat!(
        "hello world\r\x1b[6C\x1b[Kthere\n",
        "abcdef\x1b[3D\x1b[P\x1b[2@xy\x1b[31m!\x1b[m\n",
        "first\nsecond\x1b[A\r\x1b[2CX\x1b[B\n",
        "gone\x1b[2J\x1b]0;title\x07fresh",
    ).as_bytes());
    assert_eq!(lines, ["fresh"]);
    assert_eq!((row, col), (0, 5));
    let (lines, row, col) = crate::ui::console::render(concat!(
        "hello world\r\x1b[6C\x1b[Kthere\n",
        "abcdef\x1b[3D\x1b[P\x1b[2@xy\x1b[31m!\x1b[m\n",
        "first\nsecond\x1b[A\r\x1b[2CX\x1b[B\n",
    ).as_bytes());
    assert_eq!(lines, ["hello there", "abcxy!f", "fiXst", "second", ""]);
    assert_eq!((row, col), (4, 0));

    // A screen, as full-screen programs (vi) use it: rows and columns
    // from 1, the lines in between filled out.
    use crate::ui::console::render_sized;
    let (lines, row, col) = render_sized(b"\x1b[3;5Hx\x1b[1;1Hy", 5, 20);
    assert_eq!(lines, ["y", "", "    x", "", ""]);
    assert_eq!((row, col), (0, 1));
    // The alternate screen goes, and what was there comes back.
    let (lines, row, col) = render_sized(b"$ ls\nfile\n$ \x1b[?1049h\x1b[H\x1b[2Jfull\x1b[5;1Hscreen\x1b[?1049l", 5, 20);
    assert_eq!(lines, ["$ ls", "file", "$ "]);
    assert_eq!((row, col), (2, 2));
    // Insert and delete lines; erase to the end of the screen.
    let (lines, _, _) = render_sized(b"\x1b[1;1Ha\r\nb\r\nc\x1b[2;1H\x1b[L", 4, 20);
    assert_eq!(lines, ["a", "", "b", "c"]);
    let (lines, _, _) = render_sized(b"\x1b[1;1Ha\r\nb\r\nc\x1b[2;1H\x1b[M", 4, 20);
    assert_eq!(lines, ["a", "c", "", ""]);
    let (lines, row, col) = render_sized(b"\x1b[1;1Habc\r\ndef\r\nghi\x1b[2;2H\x1b[J", 4, 20);
    assert_eq!(lines, ["abc", "d", "", ""]);
    assert_eq!((row, col), (1, 1));
    // Lines wrap at the screen's width; colours and the cursor's showing
    // aren't text; a character beyond ASCII (UTF-8) is itself, in one
    // column, and a broken one is U+FFFD.
    let (lines, _, _) = render_sized(b"abcdefgh", 5, 4);
    assert_eq!(lines, ["abcd", "efgh"]);
    let (lines, row, col) = render_sized("\x1b[?25l\x1b[1;31mr\u{e9}d\x1b[0m\x1b[?25h \u{2192}\u{1f600}".as_bytes(), 5, 20);
    assert_eq!(lines, ["r\u{e9}d \u{2192}\u{1f600}"]);
    assert_eq!((row, col), (0, 6));
    let (lines, _, _) = render_sized(b"a\xc3b\xff", 5, 20);
    assert_eq!(lines, ["a\u{fffd}b\u{fffd}"]);
}

/// vi (userspace/cmd/vi.cpp), run with its keys from a script: editing
/// commands change the file as they would in vi, and the screen it draws
/// (on the console's terminal) shows the file and where the cursor is.
fn test_vi() {
    const FILE: &str = "/vi_test.txt";
    assert_eq!(crate::shell::fs::find_command("vi").as_deref(), Some("/bin/vi.elf.b64"));
    let cases: &[(&str, &str, &str)] = &[
        ("hello world\nsecond line\n", "dwjA!\x1b:wq\r", "world\nsecond line!\n"),
        ("a\nb\nc\nd\n", "2ddp:wq\r", "c\na\nb\nd\n"),
        ("foo bar baz\n", "wciwX\x1b.:wq\r", "foo X baz\n"),
        ("f(a, b) x\n", "faci(z\x1b:wq\r", "f(z) x\n"),
        ("a a a a\n", "xw.w.:wq\r", "   a\n"),
        ("aaa\naaa\n", ":%s/a/b/g\r:wq\r", "bbb\nbbb\n"),
        ("john smith\n", ":s/\\([a-z]*\\) \\([a-z]*\\)/\\2, \\1/\r:wq\r", "smith, john\n"),
        ("a1\nb\na2\nc\n", ":g/a/d\r:wq\r", "b\nc\n"),
        ("foo bar\nfoobar\nfoo\n", "*D:wq\r", "foo bar\nfoobar\n\n"),
        ("a\nb\nc\n", "qaA!\x1bjq2@a:wq\r", "a!\nb!\nc!\n"),
        ("one two\n", "yiwwviwp:wq\r", "one one\n"),
        ("x 41 y\n", "\x01u3\x01:wq\r", "x 44 y\n"),
        ("h\u{e9}llo\n", "l~x:wq\r", "h\u{c9}lo\n"),
        ("  a\n", "A\rb\x1bo\x1b:wq\r", "  a\n  b\n\n"),
        ("abc\n", "x:q\r:q!\r", "abc\n"),
    ];
    for (i, (text, keys, want)) in cases.iter().enumerate() {
        write_file(FILE, text);
        let (status, printed) = run_program_with_input("/bin/vi.elf.b64", FILE, keys, 20_000);
        let got = read_file(FILE).map(|d| String::from_utf8_lossy(&d).into_owned()).unwrap_or_default();
        assert_eq!((status, got.as_str()), (0, *want), "vi case {} ({:?}); it printed {:?}", i, keys, printed.get(printed.len().saturating_sub(300)..));
    }

    // The screen, as the console's terminal shows it (24 x 80: there's no
    // terminal to ask), up to vi leaving it when the keys run out.
    write_file(FILE, "first line\nsecond\tline\n");
    let (status, printed) = run_program_with_input("/bin/vi.elf.b64", FILE, "j$", 20_000);
    assert_eq!(status, 0);
    let drawn = &printed[..printed.rfind("\x1b[?1049l").expect("vi left its screen")];
    let (lines, row, col) = crate::ui::console::render_sized(drawn.as_bytes(), 24, 80);
    assert_eq!(lines.len(), 24, "{:?}", lines);
    assert_eq!(lines[0], "first line");
    assert_eq!(lines[1], "second  line");
    assert!(lines[2..23].iter().all(|l| l == "~"), "{:?}", lines);
    assert_eq!(lines[23].trim(), "2,11-12");
    assert_eq!((row, col), (1, 11));
    remove_file(FILE);
}

/// disasm (userspace/cmd/disasm.c, with /.kos/lib/libcapstone.dylib):
/// instruction words, a program in /bin with its .plt stubs named, and an
/// object file from `tcc -c` with its relocations.
fn test_disasm() {
    const DISASM: &str = "/bin/disasm.elf.b64";
    let (status, printed) = run_program(DISASM, "-x d503201f 0xd65f03c0 ffffffff", 20_000);
    let lines: Vec<&str> = printed.lines().map(str::trim_end).collect();
    assert_eq!((status, lines.as_slice()), (0, &[
        "       0:  d503201f  nop",
        "       4:  d65f03c0  ret",
        "       8:  ffffffff  .inst   0xffffffff   // not an instruction",
    ][..]), "{}", printed);

    let (status, printed) = run_program(DISASM, &alloc::format!("-s .plt {}", DISASM), 20_000);
    assert_eq!(status, 0, "{}", printed);
    assert!(printed.contains("AArch64 program") && printed.contains("<cs_open@plt>:"), "{}", printed);

    remove_file("/disasm_test.o");
    write_file("/disasm_test.c", "int printf(const char*, ...);\nint main(void) { printf(\"hi\\n\"); return 0; }\n");
    let (status, printed) = run_program(TCC, "-c -o /disasm_test.o /disasm_test.c", 30_000);
    assert_eq!(status, 0, "tcc: {}", printed);
    let (status, printed) = run_program(DISASM, "/disasm_test.o", 20_000);
    assert_eq!(status, 0, "{}", printed);
    assert!(printed.contains("AArch64 object file") && printed.contains("<main>:") && printed.contains("R_AARCH64_CALL26 printf"), "{}", printed);
    assert!(printed.contains("  ret"), "{}", printed);
    remove_file("/disasm_test.c");
    remove_file("/disasm_test.o");
}

/// termios on the console (kernel/src/tty.rs): a program started with
/// `run` switches it to raw mode and gets bytes as they're typed, with
/// VMIN and VTIME; with ISIG off, Ctrl+C is just a byte (it isn't
/// killed); poll only says the console is readable once something is
/// typed; with ECHO off a line is still read whole. Also libc's curses
/// calls (term.h), which describe the console.
fn test_termios_raw_mode() {
    const SOURCE: &str = "/termios.c";
    const PROGRAM: &str = "/termios.elf";
    let (status, printed) = tcc_compile(SOURCE, r#"
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <poll.h>
#include <time.h>
#include <termios.h>
#include <curses.h>
#include <term.h>

static int failures;
#define CHECK(c) do { if (!(c)) { printf("line %d: %s (errno %d)\n", __LINE__, #c, errno); failures++; } } while (0)

static long long now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static char put_buf[32];
static int put_n;
static int put(int c) { put_buf[put_n++] = (char)c; return c; }

int main(void) {
    // The console's terminfo (terminfo.c).
    int err = 0;
    CHECK(setupterm(NULL, 1, &err) == OK && err == 1 && cur_term);
    CHECK(tigetflag("xenl") == 1 && tgetflag("xn") == 1);
    CHECK(tigetnum("cols") == 80 && tgetnum("co") == 80);
    CHECK(!strcmp(tigetstr("cuu1"), "\033[A") && !strcmp(tgetstr("up", 0), "\033[A"));
    CHECK(tigetstr("nonsense") == NULL && tigetstr("cols") == (char*)-1);
    CHECK(!strcmp(tparm(tigetstr("cup"), 4L, 9L, 0L, 0L, 0L, 0L, 0L, 0L, 0L), "\033[5;10H"));
    CHECK(!strcmp(tgoto(tgetstr("cm", 0), 2, 7), "\033[8;3H"));
    CHECK(tputs("a$<5>b", 1, put) == OK && put_n == 2 && !memcmp(put_buf, "ab", 2));
    CHECK(tgetent(0, "xterm") == 1 && setupterm("dumb", 1, &err) == ERR && err == 0);

    struct termios t, raw, back;
    CHECK(isatty(0));
    CHECK(tcgetattr(0, &t) == 0);
    CHECK((t.c_lflag & (ICANON | ECHO | ISIG)) == (ICANON | ECHO | ISIG));
    raw = t;
    cfmakeraw(&raw);
    raw.c_cc[VMIN] = 0;
    raw.c_cc[VTIME] = 0;
    CHECK(tcsetattr(0, TCSAFLUSH, &raw) == 0);
    CHECK(tcgetattr(0, &back) == 0 && !(back.c_lflag & ICANON) && back.c_cc[VMIN] == 0);

    char buf[16];
    // Nothing typed: VMIN 0 doesn't wait, and poll says so.
    CHECK(read(0, buf, sizeof buf) == 0);
    struct pollfd p = {0, POLLIN, 0};
    CHECK(poll(&p, 1, 0) == 0);
    // VTIME 2: waits 0.2 s for a byte.
    raw.c_cc[VTIME] = 2;
    tcsetattr(0, TCSANOW, &raw);
    long long start = now_ms();
    CHECK(read(0, buf, sizeof buf) == 0);
    long long took = now_ms() - start;
    CHECK(took >= 150 && took < 2000);

    // VMIN 3: waits for three bytes, translated by nothing.
    raw.c_cc[VMIN] = 3;
    raw.c_cc[VTIME] = 0;
    tcsetattr(0, TCSANOW, &raw);
    printf("ready\n");
    fflush(stdout);
    CHECK(poll(&p, 1, 5000) == 1 && (p.revents & POLLIN));
    int n = 0;
    while (n < 3) {
        int got = read(0, buf + n, sizeof buf - n);
        CHECK(got > 0);
        if (got <= 0) break;
        n += got;
    }
    printf("raw:");
    for (int i = 0; i < n; i++) printf(" %02x", (unsigned char)buf[i]);
    printf("\n");

    // A line again, without echo (a password).
    struct termios quiet = t;
    quiet.c_lflag &= ~ECHO;
    CHECK(tcsetattr(0, TCSANOW, &quiet) == 0);
    printf("line?\n");
    fflush(stdout);
    char line[64];
    n = read(0, line, sizeof line - 1);
    line[n < 0 ? 0 : n] = 0;
    printf("line: %s", line);
    CHECK(tcsetattr(0, TCSANOW, &t) == 0);
    printf("%s\n", failures ? "failed" : "termios ok");
    return failures != 0;
}
"#, PROGRAM);
    assert_eq!(status, 0, "tcc said:\n{}", printed);
    let (r, w) = crate::fd::pipe();
    let stdio = [crate::fd::console(), w.clone(), w];
    let id = loader::spawn(PROGRAM, "", Console::Foreground, Some(stdio)).expect("starting the program");
    let mut out = String::new();
    // Reads what it printed until `want` shows up.
    let mut wait_for = |want: &str| {
        for _ in 0..1000 {
            let mut buf = [0u8; 256];
            while let Ok(Some(n @ 1..)) = r.read(&mut buf, false) {
                out.push_str(&String::from_utf8_lossy(&buf[..n]));
            }
            if out.contains(want) {
                return out.clone();
            }
            sleep_ms(10);
        }
        panic!("the program never printed {:?}; it printed:\n{}", want, out)
    };
    wait_for("ready\n");
    sleep_ms(100);
    // 'a', Ctrl+C, Enter: raw, so '\r' stays and Ctrl+C doesn't kill it.
    for b in [b'a', 0x03, b'\r'] {
        crate::drivers::uart::feed_input(b);
    }
    wait_for("line?\n");
    sleep_ms(100);
    for b in b"hidden\r" {
        crate::drivers::uart::feed_input(*b);
    }
    let status = status_within(id, 10_000);
    let printed = wait_for("termios ok\n");
    crate::tty::reset();
    assert_eq!((status, printed.as_str()), (0, "ready\nraw: 61 03 0d\nline?\nline: hidden\ntermios ok\n"));
    remove_file(SOURCE);
    remove_file(PROGRAM);
}

/// A clang-built program with `__thread` variables (/programs/threads_demo):
/// exec keeps the console: a program started with `run` that execs
/// another (as /bin/iex does beam.smp) becomes it, still in the
/// foreground with the keyboard, and no other program is started. A
/// program it posix_spawns doesn't get the keyboard.
fn test_exec_hands_over_the_console() {
    const SOURCE: &str = "/exec-console.c";
    const PROGRAM: &str = "/exec-console.elf";
    let (status, printed) = tcc_compile(SOURCE, r#"
#include <string.h>
#include <unistd.h>
#include <spawn.h>
#include <sys/wait.h>

int main(int argc, char** argv) {
    char* child[] = {argv[0], "child", 0};
    if (argc > 1 && !strcmp(argv[1], "child")) {
        usleep(1500 * 1000);
        return 7;
    }
    if (argc > 1 && !strcmp(argv[1], "spawn")) {
        pid_t pid;
        int st;
        if (posix_spawn(&pid, argv[0], 0, 0, child, 0)) return 1;
        waitpid(pid, &st, 0);
        return WEXITSTATUS(st);
    }
    execv(argv[0], child);
    return 1;
}
"#, PROGRAM);
    assert_eq!(status, 0, "tcc said:\n{}", printed);
    for (args, wanted) in [("exec", Console::Foreground), ("spawn", Console::Output)] {
        let stdio = [crate::fd::null(), crate::fd::null(), crate::fd::null()];
        let id = loader::spawn(PROGRAM, args, Console::Foreground, Some(stdio)).expect("starting the program");
        // The exec'd program is the same one; a spawned one is new.
        let mut found = None;
        for _ in 0..300 {
            sleep_ms(10);
            let list = process::list();
            found = if args == "exec" {
                list.into_iter().find(|p| p.task == id && p.memory > 0 && process::argv_of(id).is_some_and(|a| a.ends_with(b"child\0")))
            } else {
                list.into_iter().find(|p| p.task > id)
            };
            if found.is_some() {
                break;
            }
        }
        let found = found.unwrap_or_else(|| panic!("{}: no program running 'child'", args));
        assert_eq!(found.console, wanted, "{}", args);
        if args == "exec" {
            assert!(process::list().iter().all(|p| p.task <= id), "exec started another program");
        }
        assert_eq!(status_within(id, 10_000), 7, "{}", args);
    }
    remove_file(SOURCE);
    remove_file(PROGRAM);
}

/// each thread gets its own copies, starting as the program's image.
fn test_thread_local_storage() {
    let (status, printed) = run_program("/programs/threads_demo.elf.b64", "", 20_000);
    assert_eq!((status, printed.as_str()), (0, "threads ok\n"));
}

/// Dynamic linking (/programs/dl_demo, see userspace/ld): the kernel
/// starts the program in its interpreter, /.kos/lib/ld.so, which loads
/// libc.dylib and libdemotls.dylib (thread-local variables, found through
/// $ORIGIN/lib), and dlopen loads a plugin that calls back into it.
fn test_dynamic_linking() {
    let (status, printed) = run_program("/programs/dl_demo.elf.b64", "", 20_000);
    assert_eq!((status, printed.as_str()), (0, "dl ok\n"));
    // Its libraries' pages came from the kernel's file cache, to be shared
    // with the next program that loads them; a second run uses them.
    let (pages, files) = crate::process::page_cache_stats();
    assert!(pages >= 64 && files >= 3, "{} pages of {} files cached", pages, files);
    let (status, printed) = run_program("/programs/dl_demo.elf.b64", "", 20_000);
    assert_eq!((status, printed.as_str()), (0, "dl ok\n"));
    assert_eq!(crate::process::page_cache_stats().1, files, "the second run cached the files again");
}

/// The disk is made of packages (make disk installs them): /bin/pkg knows
/// what each file is from, and the files are what the packages had.
fn test_packages_are_installed() {
    let (status, printed) = run_program("/bin/pkg.elf.b64", "owner /bin/ls.elf.b64", 10_000);
    assert_eq!((status, printed.as_str()), (0, "/bin/ls.elf.b64: base\n"));
    let (status, printed) = run_program("/bin/pkg.elf.b64", "verify libc zlib", 20_000);
    assert_eq!((status, printed.as_str()), (0, "5 files checked, 0 missing or damaged\n"));
}

/// A program clang built that starts at main() (/bin/echo) gets its
/// arguments and exits with what main returns.
fn test_programs_can_start_at_main() {
    let (status, printed) = run_program("/bin/echo.elf.b64", "hello from main", 5_000);
    assert_eq!((status, printed.as_str()), (0, "hello from main\n"));
}

/// Lua (ports/lua, built unchanged against the libc) runs a script:
/// arithmetic, strings, tables, closures, errors, coroutines, files
/// through io, os and math.
fn test_lua_runs_a_script() {
    const SCRIPT: &str = "/lua-test.lua";
    write_file(SCRIPT, r##"
local t = {}
for i = 1, 10 do t[#t + 1] = i * i end
print(#t, t[10], 7 // 2, 7 / 2, 2^10, 10 % 3)
print(string.format("%5.2f|%g|%d|%s|%x", math.pi, 1e20, 42, "hi", 255))
print(("hello world"):upper(), ("a,b,,c"):gsub(",", ";"), ("abc"):rep(3, "-"))
local function counter() local n = 0 return function() n = n + 1 return n end end
local c = counter(); c(); print(c())
print(pcall(function() error("boom") end))
print(select("#", 1, nil, 3), tostring(nil), tonumber("0x10"), math.type(1), math.type(1.0))
local co = coroutine.wrap(function(a) local b = coroutine.yield(a + 1) return b * 2 end)
print(co(1), co(10))
local f = assert(io.open("/lua-test.txt", "w"))
f:write("line one\n", 42, "\n")
f:close()
for line in io.lines("/lua-test.txt") do io.write("[", line, "]") end
print()
print(os.remove("/lua-test.txt"), io.open("/lua-test.txt") == nil)
print(math.log(8, 2), math.floor(-2.5), math.max(3, 9, 1), math.huge, -math.huge)
print(type(os.time()), os.date("!%Y", 0), os.getenv("PATH"))
table.sort(t, function(a, b) return a > b end)
print(table.concat(t, " ", 1, 3), next({}), utf8.char(72, 228))
"##);
    let (status, printed) = run_program("/bin/lua.elf.b64", SCRIPT, 10_000);
    remove_file(SCRIPT);
    assert_eq!(status, 0, "lua failed: {}", printed);
    let expected = "10\t100\t3\t3.5\t1024.0\t1\n\
         \x203.14|1e+20|42|hi|ff\n\
         HELLO WORLD\ta;b;;c\tabc-abc-abc\n\
         2\n\
         false\t/lua-test.lua:9: boom\n\
         3\tnil\t16\tinteger\tfloat\n\
         2\t20\n\
         [line one][42]\n\
         true\ttrue\n\
         3.0\t-3\t9\tinf\t-inf\n\
         number\t1970\t/bin\n\
         100 81 64\tnil\tH\u{e4}\n";
    assert_eq!(printed, expected);
}

/// A Swift program (userspace/swift/swiftcheck) runs, and each part of
/// KOSFoundation it checks works on KOS. A disk built without the swift.org
/// toolchain has no /bin/swiftcheck, and the test is skipped.
fn test_swift_program_runs() {
    const PROGRAM: &str = "/bin/swiftcheck.elf.b64";
    if read_file(PROGRAM).is_none() {
        log::warn!("no {}: Swift test skipped (make disk without the swift.org toolchain)", PROGRAM);
        return;
    }
    let (status, printed) = run_program(PROGRAM, "", 10_000);
    assert_eq!(status, 0, "swiftcheck failed:\n{}", printed);
    assert!(printed.ends_with(" 0 failed\n"), "swiftcheck said:\n{}", printed);
}

/// A V command (userspace/cmd/seq.v) runs: V's runtime starts on the libc,
/// os.args sees the arguments, and numbers and strings print. A disk built
/// without `v` has no /bin/seq, and the test is skipped.
fn test_v_command_runs() {
    const PROGRAM: &str = "/bin/seq.elf.b64";
    if read_file(PROGRAM).is_none() {
        log::warn!("no {}: V test skipped (make disk without v)", PROGRAM);
        return;
    }
    for (args, expected) in [
        ("3", "1\n2\n3\n"),
        ("-s , 10 -3 1", "10,7,4,1\n"),
        ("-1 0.25 -0.5", "-1.00\n-0.75\n-0.50\n"),
    ] {
        let (status, printed) = run_program(PROGRAM, args, 10_000);
        assert_eq!(status, 0, "seq {} failed: {}", args, printed);
        assert_eq!(printed, expected, "seq {}", args);
    }
    let (status, _) = run_program(PROGRAM, "x", 10_000);
    assert_eq!(status, 1, "seq x should fail");
}

/// The shell runs commands in /bin that are plain .elf files as well as
/// .elf.b64 ones (which win when both are there).
fn test_commands_can_be_plain_elfs() {
    use crate::shell::fs::find_command;
    write_file("/bin/plaincmd.elf", "x");
    assert_eq!(find_command("plaincmd").as_deref(), Some("/bin/plaincmd.elf"));
    write_file("/bin/plaincmd.elf.b64", "x");
    assert_eq!(find_command("plaincmd").as_deref(), Some("/bin/plaincmd.elf.b64"));
    remove_file("/bin/plaincmd.elf");
    remove_file("/bin/plaincmd.elf.b64");
    assert_eq!(find_command("plaincmd"), None);
}

/// Java runs (make openjdk, then make disk): /bin/java starts the JVM
/// (HotSpot's server VM) from /jdk, which says its version and then runs
/// JavaDemo, interpreted, with C1 and with C2 too (ports/openjdk/JavaDemo.java: records and streams, the
/// JVM's own exceptions and a stack overflow, threads, files, sockets on
/// loopback through a Selector, big numbers, Unicode). A disk built
/// without `make openjdk` has no /bin/java, and the test is skipped.
fn test_java_runs() {
    const PROGRAM: &str = "/bin/java.elf";
    if read_file(PROGRAM).is_none() {
        log::warn!("no {}: Java test skipped (make openjdk, then make disk)", PROGRAM);
        return;
    }
    let (status, printed) = run_program(PROGRAM, "-version", 120_000);
    assert_eq!(status, 0, "java -version said:\n{}", printed);
    assert!(printed.contains("OpenJDK 64-Bit Server VM") && printed.contains("mixed mode"), "java -version said:\n{}", printed);
    // The template interpreter alone, C1 alone, and both JITs (the default).
    for args in ["-Xint", "-XX:TieredStopAtLevel=1", ""] {
        let (status, printed) = run_program(PROGRAM, &alloc::format!("{} -cp /jdk/demo JavaDemo", args), 300_000);
        assert_eq!((status, printed.as_str()), (0, "java ok\n"), "java {}", args);
    }
    // C2 (tier 4) compiles JavaDemo's hot loop.
    let (status, printed) = run_program(PROGRAM, "-XX:+PrintCompilation -cp /jdk/demo JavaDemo", 300_000);
    assert_eq!(status, 0);
    // (The compiler threads may print more after it.)
    assert!(printed.lines().any(|l| l == "java ok"), "{}", printed);
    assert!(
        printed.lines().any(|l| l.contains("JavaDemo::sieve") && l.split_whitespace().any(|w| w == "4")),
        "C2 never compiled JavaDemo::sieve:\n{}", printed
    );
}

/// javac runs on KOS (make openjdk, then make disk): /bin/javac compiles
/// a program, with a record, a lambda and a generic method, and java runs
/// the classes it made.
fn test_javac_runs() {
    const JAVAC: &str = "/bin/javac.elf";
    const SOURCE: &str = "/JavacHello.java";
    if read_file(JAVAC).is_none() {
        log::warn!("no {}: javac test skipped (make openjdk, then make disk)", JAVAC);
        return;
    }
    write_file(SOURCE, r#"
import java.util.List;
import java.util.function.Function;

public class JavacHello {
    record Pair<A, B>(A a, B b) {}

    static <T, R> List<R> map(List<T> list, Function<T, R> f) {
        return list.stream().map(f).toList();
    }

    public static void main(String[] args) {
        var p = new Pair<>("javac", 27);
        System.out.println(p.a() + " " + p.b() + " " + map(List.of(1, 2, 3), x -> x * x));
    }
}
"#);
    let (status, printed) = run_program(JAVAC, "-d / /JavacHello.java", 600_000);
    remove_file(SOURCE);
    assert_eq!((status, printed.as_str()), (0, ""), "javac said:\n{}", printed);
    let (status, printed) = run_program("/bin/java.elf", "-cp / JavacHello", 120_000);
    remove_file("/JavacHello.class");
    remove_file("/JavacHello$Pair.class");
    assert_eq!((status, printed.as_str()), (0, "javac 27 [1, 4, 9]\n"));
}

/// Erlang runs (make otp, then make disk): /bin/erl boots BEAM from /otp,
/// which evaluates an expression and halts. It checks processes (10,000
/// spawned), bignums, float printing and parsing, timers (timer:sleep is a
/// receive with a timeout), the scheduler count, and that BeamAsm, the JIT,
/// runs it (emu_flavor). A disk built without `make otp` has no /bin/erl,
/// and the test is skipped.
fn test_erlang_runs() {
    const PROGRAM: &str = "/bin/erl.elf";
    if read_file(PROGRAM).is_none() {
        log::warn!("no {}: Erlang test skipped (make otp, then make disk)", PROGRAM);
        return;
    }
    // No spaces: the arguments are split on them.
    let eval = concat!(
        "io:format(\"~w~n\",[{hello,",
        "lists:sum(lists:seq(1,100)),",
        "length([spawn(lists,seq,[1,X])||X<-lists:seq(1,10000)]),",
        "list_to_integer(\"1\"++lists:duplicate(30,$0))*7,",
        "list_to_atom(float_to_list(0.1+0.2,[short])),",
        "list_to_float(\"2.5e-3\"),",
        "timer:sleep(10),",
        "erlang:system_info(schedulers_online),",
        // jit: BeamAsm compiled the code above to machine code.
        "erlang:system_info(emu_flavor)}]),halt()."
    );
    let (status, printed) = run_program(PROGRAM, &alloc::format!("-noshell -eval {}", eval), 120_000);
    assert_eq!(
        (status, printed.as_str()),
        (0, "{hello,5050,10000,7000000000000000000000000000000,'0.30000000000000004',0.0025,ok,2,jit}\n"),
    );
}

/// Erlang ports: os:cmd runs a command with /bin/sh (through beam's
/// forker, erl_child_setup), and a spawned port gives its exit status.
/// Then Elixir's System.cmd.
fn test_erlang_ports() {
    const PROGRAM: &str = "/bin/erl.elf";
    if read_file(PROGRAM).is_none() {
        log::warn!("no {}: Erlang ports test skipped (make otp, then make disk)", PROGRAM);
        return;
    }
    // No spaces: the arguments are split on them ("\s" is one in Erlang).
    let eval = concat!(
        "P=open_port({spawn,\"sh\\s-c\\s'exit\\s7'\"},[exit_status]),",
        "S=receive{P,{exit_status,X}}->(X)end,",
        "io:format(\"~p~n\",[{os:cmd(\"echo\\shi\"),os:cmd(\"echo\\s$((6*7))|cat\"),S}]),halt()."
    );
    let (status, printed) = run_program(PROGRAM, &alloc::format!("-noshell -eval {}", eval), 120_000);
    assert_eq!((status, printed.as_str()), (0, "{\"hi\\n\",\"42\\n\",7}\n"));

    const ELIXIR: &str = "/bin/elixir.elf";
    if read_file(ELIXIR).is_none() {
        return;
    }
    let expr = "IO.inspect({System.cmd(\"echo\",[\"hi\"]),System.cmd(\"sh\",[\"-c\",\"exit\\s5\"])})";
    let (status, printed) = run_program(ELIXIR, &alloc::format!("-e {}", expr), 180_000);
    assert_eq!((status, printed.as_str()), (0, "{{\"hi\\n\", 0}, {\"\", 5}}\n"));
}

/// The Erlang shell (no -noshell) reads expressions from stdin, line by
/// line, as it would from the Terminal, and prints their values.
fn test_erlang_shell() {
    const PROGRAM: &str = "/bin/erl.elf";
    if read_file(PROGRAM).is_none() {
        log::warn!("no {}: Erlang shell test skipped (make otp, then make disk)", PROGRAM);
        return;
    }
    let input = "X = 6 * 7.\nio:format(\"answer ~p~n\", [X]).\nlists:reverse([1, 2, 3]).\nhalt().\n";
    // The usual shell, and -oldshell, which /bin/erl uses in the Terminal.
    for args in ["", "-oldshell"] {
        let (status, printed) = run_program_with_input(PROGRAM, args, input, 120_000);
        assert_eq!(status, 0, "erl {} said:\n{}", args, printed);
        assert!(printed.contains("answer 42"), "erl {} said:\n{}", args, printed);
        assert!(printed.contains("[3,2,1]"), "erl {} said:\n{}", args, printed);
    }
}

/// Erlang's TCP (gen_tcp, through inet_drv on KOS's sockets): it listens
/// on the test port and connects to itself through this computer's
/// forwarded port (KOS has no loopback), and the message comes back.
fn test_erlang_tcp() {
    const PROGRAM: &str = "/bin/erl.elf";
    const SCRIPT: &str = "/erl_tcp.script";
    if read_file(PROGRAM).is_none() {
        log::warn!("no {}: Erlang TCP test skipped (make otp, then make disk)", PROGRAM);
        return;
    }
    write_file(SCRIPT, r#"
{ok, L} = gen_tcp:listen(7321, [binary, {active, false}, {reuseaddr, true}]),
spawn(fun() ->
    {ok, S} = gen_tcp:accept(L),
    {ok, D} = gen_tcp:recv(S, 0),
    ok = gen_tcp:send(S, <<"echo:", D/binary>>),
    gen_tcp:close(S)
end),
{ok, C} = gen_tcp:connect({10, 0, 2, 2}, 47321, [binary, {active, false}]),
ok = gen_tcp:send(C, <<"hi">>),
{ok, R} = gen_tcp:recv(C, 0, 10000),
gen_tcp:close(C),
gen_tcp:close(L),
io:format("~s~n", [R]).
"#);
    let (status, printed) = run_program(PROGRAM, "-noshell -eval {ok,_}=file:script(\"/erl_tcp.script\"),halt().", 120_000);
    remove_file(SCRIPT);
    assert_eq!((status, printed.as_str()), (0, "echo:hi\n"));
}

/// Elixir runs on Erlang (/bin/elixir, with Elixir's .beam files in
/// /otp/elixir): an expression with ranges, captures, Unicode strings, maps
/// and bignums. Skipped on a disk without it (make otp on a computer
/// without Elixir).
fn test_elixir_runs() {
    const PROGRAM: &str = "/bin/elixir.elf";
    if read_file(PROGRAM).is_none() {
        log::warn!("no {}: Elixir test skipped (make otp with Elixir installed, then make disk)", PROGRAM);
        return;
    }
    // No spaces: the arguments are split on them.
    let expr = "IO.inspect({Enum.map(1..3,&(&1*2)),String.upcase(\"h\u{e9}llo\"),Map.new([{:a,1}]),Integer.pow(2,100)})";
    let (status, printed) = run_program(PROGRAM, &alloc::format!("-e {}", expr), 180_000);
    assert_eq!(
        (status, printed.as_str()),
        (0, "{[2, 4, 6], \"H\u{c9}LLO\", %{a: 1}, 1267650600228229401496703205376}\n"),
    );
}

/// IEx, Elixir's shell, reads expressions from stdin and prints values.
fn test_iex() {
    const PROGRAM: &str = "/bin/iex.elf";
    if read_file(PROGRAM).is_none() {
        log::warn!("no {}: IEx test skipped (make otp with Elixir installed, then make disk)", PROGRAM);
        return;
    }
    let input = "x = 6 * 7\nIO.puts(\"iex says #{x}\")\nEnum.reverse([1, 2, 3])\nSystem.halt()\n";
    let (status, printed) = run_program_with_input(PROGRAM, "", input, 180_000);
    assert_eq!(status, 0, "iex said:\n{}", printed);
    assert!(printed.contains("iex says 42"), "iex said:\n{}", printed);
    assert!(printed.contains("[3, 2, 1]"), "iex said:\n{}", printed);
}

/// A command written in Elixir (userspace/cmd/freq.ex, compiled to
/// /bin/freq.beams): the shell finds it by name, the loader runs it on
/// Erlang, it reads stdin, and its exit status comes back.
fn test_elixir_command() {
    if read_file("/bin/freq.beams").is_none() || read_file("/bin/elixir.elf").is_none() {
        log::warn!("no /bin/freq.beams or /bin/elixir.elf: Elixir command test skipped (make otp with Elixir installed, then make disk)");
        return;
    }
    assert_eq!(crate::shell::fs::find_command("freq").as_deref(), Some("/bin/freq.beams"));
    let (status, printed) = run_program_with_input("/bin/freq.beams", "", "The cat and the hat.\nTHE end, caf\u{e9} caf\u{e9}\n", 180_000);
    assert_eq!((status, printed.as_str()), (0, "3\tthe\n2\tcaf\u{e9}\n1\tand\n1\tcat\n1\tend\n1\that\n"));
    let (status, printed) = run_program("/bin/freq.beams", "/no/such/file", 180_000);
    assert_eq!((status, printed.as_str()), (1, "freq: /no/such/file: no such file or directory\n"));
}

/// Commands written in Java (userspace/cmd/sort.java), Kotlin (uniq.kt)
/// and Scala (json.scala), built into /bin/<name>.jar: the shell finds
/// them by name, the loader runs them on the JVM (uniq with Kotlin's
/// runtime from /.kos/lib/kotlin, json with Scala's from /.kos/lib/scala),
/// they read stdin and files, and their exit statuses come back.
fn test_jvm_commands() {
    if read_file("/bin/sort.jar").is_none() || read_file("/bin/uniq.jar").is_none() || read_file("/bin/java.elf").is_none() {
        log::warn!("no /bin/sort.jar, /bin/uniq.jar or /bin/java.elf: Java and Kotlin command test skipped (make openjdk, with kotlinc for uniq, then make disk)");
        return;
    }
    assert_eq!(crate::shell::fs::find_command("sort").as_deref(), Some("/bin/sort.jar"));
    assert_eq!(crate::shell::fs::find_command("uniq").as_deref(), Some("/bin/uniq.jar"));
    let input = "pear\nApple\n10\napple\n9\npear\n";
    let (status, printed) = run_program_with_input("/bin/sort.jar", "", input, 120_000);
    assert_eq!((status, printed.as_str()), (0, "10\n9\nApple\napple\npear\npear\n"));
    let (status, printed) = run_program_with_input("/bin/sort.jar", "-rnu", input, 120_000);
    assert_eq!((status, printed.as_str()), (0, "10\n9\npear\napple\nApple\n"));
    let (status, printed) = run_program("/bin/sort.jar", "/no/such/file", 120_000);
    assert_eq!((status, printed.as_str()), (1, "sort: /no/such/file: no such file\n"));
    let (status, printed) = run_program_with_input("/bin/uniq.jar", "-c -i", "a\nA\nb\nb\nb\na\n", 120_000);
    assert_eq!((status, printed.as_str()), (0, "      2 a\n      3 b\n      1 a\n"));
    let (status, printed) = run_program("/bin/uniq.jar", "-x", 120_000);
    assert_eq!(status, 2, "uniq -x said:\n{}", printed);
    // Scala (json.scala), with Scala's library from /.kos/lib/scala.
    if read_file("/bin/json.jar").is_none() {
        log::warn!("no /bin/json.jar: Scala command test skipped (scalac on this computer, then make disk)");
        return;
    }
    assert_eq!(crate::shell::fs::find_command("json").as_deref(), Some("/bin/json.jar"));
    let input = "{\"a\": [1, -2.5e3, true, null], \"b\": {\"c\": \"x\\u00e9\"}, \"e\": []}";
    let (status, printed) = run_program_with_input("/bin/json.jar", "", input, 120_000);
    assert_eq!(
        (status, printed.as_str()),
        (0, "{\n  \"a\": [\n    1,\n    -2.5e3,\n    true,\n    null\n  ],\n  \"b\": {\n    \"c\": \"x\u{e9}\"\n  },\n  \"e\": []\n}\n")
    );
    let (status, printed) = run_program_with_input("/bin/json.jar", "-c", "[ 1 , {\"k\" : \"v\"} ]", 120_000);
    assert_eq!((status, printed.as_str()), (0, "[1,{\"k\":\"v\"}]\n"));
    let (status, printed) = run_program_with_input("/bin/json.jar", "", "{\"a\":[1,\n  2,]}", 120_000);
    assert_eq!((status, printed.as_str()), (1, "json: stdin:2:5: unexpected ']'\n"));
}

pub fn run() {
    // The loader task reaps finished programs; let boot settle first.
    sleep_ms(200);
    crate::test::run_all(&[
        &test_program_exits,
        &test_returning_from_start_exits,
        &test_reading_kernel_memory_kills,
        &test_writing_kernel_memory_kills,
        &test_privileged_instruction_kills,
        &test_stack_overflow_hits_guard_page,
        &test_syscall_with_kernel_pointer_fails,
        &test_heap_memory_is_the_programs_own,
        &test_programs_have_separate_memory,
        &test_big_allocation_grows_the_heap,
        &test_big_program_image_loads,
        &test_many_programs_at_once,
        &test_finished_programs_give_memory_back,
        &test_freed_heap_pages_go_back,
        &test_stack_grows_on_demand,
        &test_syscall_buffer_on_untouched_stack,
        &test_kill_ends_a_looping_program,
        &test_kill_wakes_a_sleeping_program,
        &test_killed_programs_sound_stops,
        &test_programs_run_on_program_cores,
        &test_programs_run_in_parallel,
        &test_wakeups_reach_program_cores_quickly,
        &test_idle_cores_stop_ticking,
        &test_kernel_tasks_cant_be_killed,
        &test_usb_keyboard_and_mouse_attach,
        &test_private_folders_and_system_files,
        &test_programs_act_as_who_started_them,
        &test_programs_have_their_own_folder,
        &test_exit_status,
        &test_stdout_goes_into_a_pipe,
        &test_read_line_from_a_pipe,
        &test_tcc_compiles_and_runs_a_program,
        &test_posix_file_calls,
        &test_posix_process_calls,
        &test_posix_system_calls,
        &test_pthreads,
        &test_fork,
        &test_timers,
        &test_dash,
        &test_exec_hands_over_the_console,
        &test_termios_raw_mode,
        &test_terminal_follows_escape_codes,
        &test_vi,
        &test_disasm,
        &test_regex,
        &test_thread_local_storage,
        &test_dynamic_linking,
        &test_tcc_builds_dynamic_programs_and_libraries,
        &test_programs_share_library_pages,
        &test_cxx_runs,
        &test_faults_are_signals,
        &test_libffi,
        &test_packages_are_installed,
        &test_libc_for_ports,
        &test_programs_can_start_at_main,
        &test_lua_runs_a_script,
        &test_swift_program_runs,
        &test_v_command_runs,
        &test_commands_can_be_plain_elfs,
        &test_erlang_runs,
        &test_erlang_ports,
        &test_erlang_shell,
        &test_erlang_tcp,
        &test_java_runs,
        &test_javac_runs,
        &test_elixir_runs,
        &test_iex,
        &test_elixir_command,
        &test_jvm_commands,
    ]);
}
