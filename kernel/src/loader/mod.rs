//! Program loading: `run`/`bg` push a job onto `JOBS`, and the loader task
//! (`user_task_runner_1`) reads the file, loads it into a new process (see
//! `process`), and starts it. ELF programs are stored base64-encoded
//! (`.elf.b64`); K programs (`.kbin`) are loaded as they are. A command
//! written in Elixir (`.beams`) is run by /bin/elixir, and one written in
//! Java or Kotlin (`.jar`) by /bin/java (see `runner_job`).
//!
//! The loader task also cleans up after programs that have exited.

pub mod elf;
pub mod kbin;

use alloc::collections::VecDeque;
use alloc::string::String;
use alloc::vec;
use alloc::vec::Vec;
use core::sync::atomic::{AtomicBool, Ordering};
use base64::Engine;
use crate::mm::layout::PAGE_SIZE;
use crate::filesys::fs_ipc::FsRequest;
use crate::filesys::fs_ipc::FsResponse;
use crate::filesys::backend::FsError;
use crate::filesys::fs_ipc::fs_call_as;
use crate::users::Uid;
use crate::println;
use crate::fd::Fd;
use crate::process::{self, Console, NewProcess, USER_BASE, HEAP_LIMIT, INTERP_BASE, EXIT_STUB};
use crate::scheduler::TaskId;
use crate::std::lock::irq_mutex::IrqMutex;
use self::elf::load_elf;

/// Who's starting a program, and where: it gets these from them.
#[derive(Clone)]
pub struct Starter {
    /// Who it runs as.
    pub uid: Uid,
    /// Logging out leaves it running (see `process::NewProcess::set_daemon`).
    pub daemon: bool,
    /// Its current folder, and where its path is looked up.
    pub cwd: String,
}

impl Starter {
    /// The calling task: a program (its spawns are daemons if it is one),
    /// or the shell or desktop (in the shell's folder).
    pub fn caller() -> Self {
        Self { uid: crate::scheduler::current_uid(), daemon: process::is_daemon(), cwd: caller_cwd() }
    }
}

/// The calling program's current folder, or the shell's for a kernel task.
pub fn caller_cwd() -> String {
    process::cwd().unwrap_or_else(crate::shell::fs::current_cwd)
}

struct Job {
    path: String,
    args: String,
    console: Console,
    /// Its stdin, stdout and stderr, if not the console's.
    stdio: Option<[Fd; 3]>,
    starter: Starter,
    /// Its argv and environment blocks, if given (see `spawn_v`).
    argv: Option<Vec<u8>>,
    env: Option<Vec<u8>>,
    straced: bool,
}

static JOBS: IrqMutex<VecDeque<Job>> = IrqMutex::new(VecDeque::new());
/// A `run` job hasn't been started (or failed to start) yet.
static FOREGROUND_PENDING: AtomicBool = AtomicBool::new(false);

fn queue(path: String, args: String, console: Console, straced: bool) {
    let mut starter = Starter::caller();
    // Root's background programs are servers that outlive a session.
    starter.daemon = console == Console::Detached && starter.uid == crate::users::ROOT;
    JOBS.lock().push_back(Job { path, args, console, stdio: None, starter, argv: None, env: None, straced });
    // The loader task waits on the same queue as programs exiting.
    process::EXITED.wake_all();
}

/// Starts a program whose output goes to the Terminal, without waiting
/// for it (the Programs window).
pub fn run(path: String) {
    queue(path, String::new(), Console::Output, false);
}

/// Starts a program detached from the console (`bg`), with `args` as its
/// command-line arguments.
pub fn run_background(path: String, args: String) {
    queue(path, args, Console::Detached, false);
}

/// Runs a program in the foreground (`run`, or a command from `/bin`): it
/// gets the console, and this returns once it has exited, or Ctrl+C has
/// ended it.
pub fn run_foreground(path: String, args: String, straced: bool) {
    process::take_interrupted();
    FOREGROUND_PENDING.store(true, Ordering::SeqCst);
    queue(path, args, Console::Foreground, straced);
    process::EXITED.wait_until(|| !FOREGROUND_PENDING.load(Ordering::SeqCst) && !process::foreground_running());
    crate::tty::reset();
    if process::take_interrupted() {
        println!("^C");
    }
}

/// Runs a pipeline in the foreground: each (path, args, stdin/stdout/
/// stderr) is started at once, and this returns once they've all ended,
/// or Ctrl+C has ended them.
pub fn run_pipeline(programs: Vec<(String, String, [Fd; 3])>) {
    process::take_interrupted();
    for (path, args, stdio) in programs {
        // Dropping a program that didn't start closes its ends of the
        // pipes, so its neighbours see the end of their input.
        if let Err(e) = spawn(&path, &args, Console::Foreground, Some(stdio)) {
            println!("can't run {}: {}", path, e);
        }
    }
    process::EXITED.wait_until(|| !process::foreground_running());
    crate::tty::reset();
    if process::take_interrupted() {
        println!("^C");
    }
}

/// Reads program `path` as its starter: you can only run what you can read.
fn read_program(path: &str, starter: &Starter) -> Result<Vec<u8>, &'static str> {
    let bytes = match fs_call_as(starter.uid, FsRequest::Read { cwd: starter.cwd.clone(), path: String::from(path) }) {
        FsResponse::Data(bytes) => bytes,
        FsResponse::Err(FsError::PermissionDenied) => return Err("permission denied"),
        _ => return Err("can't read it"),
    };
    if path.ends_with(".kbin") {
        return Ok(bytes);
    }
    if path.ends_with(".elf.b64") {
        let mut elf = vec![0u8; bytes.len()];
        let len = base64::engine::general_purpose::STANDARD.decode_slice(&bytes, &mut elf).map_err(|_| "it isn't base64")?;
        elf.truncate(len);
        return Ok(elf);
    }
    if path.ends_with(".elf") {
        return Ok(bytes);
    }
    if bytes.starts_with(&elf::ELF_MAGIC) {
        return Ok(bytes);
    }
    if bytes.starts_with(kbin::KBIN_MAGIC) {
        return Ok(bytes);
    }
    Err("invalid file")
}

/// What runs a command written in Elixir (a `.beams` file: see
/// ports/otp/kos_cmd.erl), from `make otp`: `elixir --run-beams <file>`.
const BEAMS_RUNNER: (&str, &str, &str) = ("/bin/elixir.elf", "elixir", "--run-beams");
/// What runs a command written in Java or Kotlin (a `.jar`: see
/// ports/openjdk/jvm_cmd.sh), from `make openjdk`: `java -jar <file>`.
const JAR_RUNNER: (&str, &str, &str) = ("/bin/java.elf", "java", "-jar");

/// A job for a file another program runs (`runner`: its path, its argv[0]
/// and the option before the file) as the job that runs it: `<runner>
/// <option> <file> <args>`, with the file's path made absolute (the runner
/// may look from elsewhere). Given an argv, its arguments are kept.
fn runner_job(job: &Job, runner: (&str, &str, &str)) -> Job {
    let (path, name, option) = runner;
    let file = crate::filesys::perms::normalize(&job.starter.cwd, &job.path);
    let argv = job.argv.as_ref().map(|argv| {
        let mut new = Vec::new();
        for word in [name, option, file.as_str()] {
            new.extend_from_slice(word.as_bytes());
            new.push(0);
        }
        // Everything after argv[0].
        if let Some(at) = argv.iter().position(|&b| b == 0) {
            new.extend_from_slice(&argv[at + 1..]);
        }
        new
    });
    Job {
        path: String::from(path),
        args: alloc::format!("{} {} {}", option, file, job.args).trim_end().into(),
        console: job.console,
        stdio: job.stdio.clone(),
        starter: job.starter.clone(),
        argv,
        env: job.env.clone(),
        straced: false,
    }
}

/// Loads and starts one job, or says why it couldn't.
fn start(job: &Job) -> Result<TaskId, String> {
    let loaded = load_job(job)?;
    let id = if job.straced { process::start_straced(loaded.new, loaded.entry, loaded.image_end, loaded.tp)? } else { process::start(loaded.new, loaded.entry, loaded.image_end, loaded.tp)? };
    log::debug!("{}: task {}, image {:#x}..{:#x}, {}", job.path, id, USER_BASE, loaded.image_end, job.console.name());
    Ok(id)
}

/// A program loaded into a new address space, ready to start.
struct Loaded {
    new: NewProcess,
    entry: usize,
    image_end: usize,
    /// Its first thread's thread pointer.
    tp: usize,
}

/// Reads and loads one job's program.
fn load_job(job: &Job) -> Result<Loaded, String> {
    if job.path.ends_with(".beams") {
        return load_job(&runner_job(job, BEAMS_RUNNER));
    }
    if job.path.ends_with(".jar") {
        return load_job(&runner_job(job, JAR_RUNNER));
    }
    let image = read_program(&job.path, &job.starter).map_err(String::from)?;
    log::debug!("{}: {} byte image", job.path, image.len());
    let name = job.path.rsplit('/').next().unwrap_or(&job.path);
    let name = name.trim_end_matches(".b64").trim_end_matches(".elf").trim_end_matches(".kbin");
    let mut new = new_process(name, &job.args, job.console, job.stdio.clone(), &job.starter)?;
    if let Some(argv) = &job.argv {
        new.set_argv(argv);
    }
    if let Some(env) = &job.env {
        new.set_env(env);
    }
    new.set_exe(&crate::filesys::perms::absolute(&job.starter.cwd, &job.path));
    load(new, &image, job.path.ends_with(".kbin"), &job.starter)
}

/// Turns the calling program into program `path` (execve), given argv and
/// an environment block (None: the caller's). `frame` is the caller's
/// registers, which start the new program when the syscall returns.
/// Returns only if it couldn't, with the caller as it was.
pub fn exec(path: &str, argv: &[u8], env: Option<&[u8]>, frame: &mut crate::scheduler::task::TrapFrame) -> Result<(), String> {
    let console = process::console().ok_or("not a program")?;
    let argv = if argv.is_empty() { None } else { Some(Vec::from(argv)) };
    let job = Job { path: String::from(path), args: String::new(), console, stdio: None, starter: Starter::caller(), argv, env: env.map(Vec::from), straced: false };
    let loaded = load_job(&job)?;
    process::exec(loaded.new, loaded.entry, loaded.image_end, loaded.tp, frame)?;
    log::debug!("exec {}: image {:#x}..{:#x}", path, USER_BASE, loaded.image_end);
    Ok(())
}

/// Loads and starts program `path` straight away (for a program's
/// `spawn`), returning its task id. `stdio` is its stdin, stdout and
/// stderr; without it, it gets what `console` says. It runs as the
/// caller, in its folder, and is a daemon if the caller is.
pub fn spawn(path: &str, args: &str, console: Console, stdio: Option<[Fd; 3]>) -> Result<TaskId, String> {
    start(&Job { path: String::from(path), args: String::from(args), console, stdio, starter: Starter::caller(), argv: None, env: None, straced: false })
}

/// `spawn`, given argv (NUL-ended strings, argv[0] first: the program
/// sees that as its name) and an environment block (None: the caller's).
pub fn spawn_v(path: &str, argv: &[u8], env: Option<&[u8]>, console: Console, stdio: Option<[Fd; 3]>) -> Result<TaskId, String> {
    let argv = if argv.is_empty() { None } else { Some(Vec::from(argv)) };
    start(&Job { path: String::from(path), args: String::new(), console, stdio, starter: Starter::caller(), argv, env: env.map(Vec::from), straced: false })
}

/// Somewhere to load a program: the ELF and K loaders write through this.
/// Addresses are the program's own.
pub trait ProgramMemory {
    /// Makes `va..va+len` usable, zero-filled where nothing is there yet.
    fn map(&mut self, va: usize, len: usize) -> Result<(), &'static str>;
    /// Copies `bytes` to `va`, which must be mapped.
    fn write(&mut self, va: usize, bytes: &[u8]) -> Result<(), &'static str>;
}

/// Starts a program from an ELF (or, if `kbin`, a K program) in memory,
/// as `starter` says.
pub fn start_image(name: &str, args: &str, image: &[u8], kbin: bool, console: Console, stdio: Option<[Fd; 3]>, starter: &Starter) -> Result<TaskId, String> {
    let new = new_process(name, args, console, stdio, starter)?;
    let loaded = load(new, image, kbin, starter)?;
    let id = process::start(loaded.new, loaded.entry, loaded.image_end, loaded.tp)?;
    log::debug!("{}: task {}, image {:#x}..{:#x}, {}", name, id, USER_BASE, loaded.image_end, console.name());
    Ok(id)
}

/// A process for program `name`, not loaded yet.
fn new_process(name: &str, args: &str, console: Console, stdio: Option<[Fd; 3]>, starter: &Starter) -> Result<NewProcess, String> {
    let mut new = NewProcess::new(name, console, starter.uid).ok_or("out of memory")?;
    new.inherit_from_caller();
    if starter.daemon {
        new.set_daemon();
    }
    new.set_cwd(&starter.cwd);
    new.set_args(args);
    if let Some(stdio) = stdio {
        new.set_stdio(stdio);
    }
    Ok(new)
}

/// Loads `image` into `new`. A dynamically linked ELF (one with a
/// PT_INTERP) is loaded as it is, unrelocated, along with its interpreter,
/// which is where it starts: the interpreter loads its libraries, does
/// its relocations and then jumps to its entry point (see userspace/ld).
fn load(mut new: NewProcess, image: &[u8], kbin: bool, starter: &Starter) -> Result<Loaded, String> {
    use alloc::format;
    let interp = if kbin { None } else { elf::interp(image) };
    let loaded = if kbin {
        crate::loader::kbin::load_kbin(image, USER_BASE..HEAP_LIMIT, &mut new).map_err(|e| format!("bad K program: {:?}", e))
    } else {
        load_elf(image, USER_BASE, USER_BASE..HEAP_LIMIT, &mut new, interp.is_none()).map_err(|e| format!("bad ELF: {:?}", e))
    };
    // On failure, dropping `new` frees whatever was mapped.
    let (mut entry, image_end) = loaded?;
    if let Some(path) = interp {
        let ld = read_program(&path, starter).map_err(|e| format!("its interpreter {}: {}", path, e))?;
        if elf::interp(&ld).is_some() {
            return Err(format!("its interpreter {} needs one too", path));
        }
        let (ld_entry, _) = load_elf(&ld, INTERP_BASE, INTERP_BASE..EXIT_STUB, &mut new, true).map_err(|e| format!("bad interpreter {}: {:?}", path, e))?;
        let (phdr, phnum) = elf::phdrs(image, USER_BASE).ok_or("its program headers aren't loaded")?;
        let fixed = image.get(16..18) == Some(&2u16.to_le_bytes());
        new.set_dl(elf::DlInfo { base: if fixed { 0 } else { USER_BASE }, phdr, phnum, entry, interp_base: INTERP_BASE });
        entry = ld_entry;
    }
    // The first thread's TLS block, after the image (before the heap).
    let tls = if kbin { None } else { elf::tls_image(image) };
    let (tp, image_end) = setup_tls(&mut new, tls, image_end)?;
    new.set_tls(tls.unwrap_or_default());
    Ok(Loaded { new, entry, image_end, tp })
}

/// Lays out a TLS block at the first page after `image_end` (AArch64's
/// variant 1): a 16-byte thread control block at the thread pointer, all
/// zeros (libc keeps its thread pointer in its second word), then the TLS
/// image at the next multiple of its alignment, `.tdata` copied in and
/// `.tbss` zero. A program without TLS gets the control block alone.
/// Returns the thread pointer and where the image (with the block) ends.
fn setup_tls(mem: &mut NewProcess, tls: Option<elf::TlsImage>, image_end: usize) -> Result<(usize, usize), String> {
    let tls = tls.unwrap_or(elf::TlsImage { addr: 0, filesz: 0, memsz: 0, align: 16, offset: 0 });
    let align = tls.align.max(16);
    let tp = (image_end + PAGE_SIZE - 1) & !(PAGE_SIZE - 1);
    let offset = 16usize.next_multiple_of(align);
    let size = offset + tls.memsz;
    mem.map(tp, size).map_err(String::from)?;
    if tls.filesz > 0 {
        let mut tdata = vec![0u8; tls.filesz];
        if !mem.read(tls.addr, &mut tdata) {
            return Err(String::from("bad TLS segment"));
        }
        mem.write(tp + offset, &tdata).map_err(String::from)?;
    }
    Ok((tp, tp + size))
}

pub extern "C" fn user_task_runner_1() -> ! {
    loop {
        let mut job = None;
        process::EXITED.wait_until(|| {
            job = JOBS.lock().pop_front();
            job.is_some() || process::needs_reaping()
        });
        if process::needs_reaping() {
            process::reap();
        }
        let Some(job) = job else { continue };
        log::info!("loading {}", job.path);
        if let Err(e) = start(&job) {
            log::error!("{}: {}", job.path, e);
            println!("can't run {}: {}", job.path, e);
        }
        if job.console == Console::Foreground {
            FOREGROUND_PENDING.store(false, Ordering::SeqCst);
            process::EXITED.wake_all();
        }
    }
}
