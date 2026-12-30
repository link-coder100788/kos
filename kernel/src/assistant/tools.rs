//! K-AI's tools: one function per intent, built on the kernel's own
//! functions. Each returns K-AI's answer as text, so the shell and a chat
//! window can both show it. Facts come from live system data, never from
//! the model.
//!
//! Dangerous intents (see `dangerous`) never act straight away: they check
//! what they'd do, then return a question, and only act once you say yes.

use alloc::boxed::Box;
use alloc::format;
use alloc::string::{String, ToString};
use alloc::vec::Vec;
use core::sync::atomic::{AtomicU64, Ordering};
use kai::Understanding;
use log::{Level, LevelFilter};
use crate::arch::timer;
use crate::filesys::fs_ipc::{fs_call, FsRequest, FsResponse};
use crate::klog::{self, Snapshot};

/// Known site names, for "open wikipedia". Anything with a dot is taken
/// as an address, and anything else is searched for.
const SITES: &[(&str, &str)] = &[
    ("wikipedia", "https://en.wikipedia.org/"),
    ("google", "https://www.google.com/"),
    ("debian", "https://www.debian.org/"),
    ("github", "https://github.com/"),
    ("wiby", "https://wiby.me/"),
    ("hacker news", "https://news.ycombinator.com/"),
    ("osdev wiki", "https://wiki.osdev.org/"),
    ("osdev", "https://wiki.osdev.org/"),
    ("rust", "https://www.rust-lang.org/"),
    ("the rust website", "https://www.rust-lang.org/"),
    ("duckduckgo", "https://duckduckgo.com/"),
    ("youtube", "https://www.youtube.com/"),
    ("reddit", "https://www.reddit.com/"),
    ("example", "https://example.com/"),
];

/// What K-AI can do, shown for `help` and for an empty request.
pub const HELP: &str = "I can tell you the time, what's running, how much memory is free, how long KOS has been
up, whether the network is connected and who you're logged in as; ping a host; open a website;
list files; change settings like the volume, wallpaper and resolution; play music or a sound
and stop it; start a program or window; stop a program or delete a file (I'll always ask
first); and read the log to explain what went wrong. Try:
  kai what time is it?        kai what's running?            kai how much memory is free?
  kai am i connected?         kai ping debian.org            kai open wikipedia
  kai turn the volume down    kai wallpaper ocean            kai set resolution to 1280x720
  kai play chime              kai stop the music             kai who am i?
  kai run lua                 kai open paint                 kai kill lua
  kai what went wrong?        kai why isn't the network working?";

/// Intents that change or destroy something. K-AI only offers these when
/// the model is at least `DANGEROUS_CONFIDENT` sure, and always asks first.
pub fn dangerous(intent: &str) -> bool {
    matches!(intent, "delete_file" | "kill_program")
}

/// The confidence a dangerous intent needs before K-AI even asks.
pub const DANGEROUS_CONFIDENT: f32 = 0.9;

/// What a tool did: answered, or wants a yes before going ahead.
pub enum Outcome {
    Done(String),
    Confirm { question: String, action: Pending },
    /// Start the program at `path`. The caller does it: the shell runs it
    /// in the foreground, the chat window with its output in the Terminal.
    Run { name: String, path: String },
}

/// An action waiting for your yes.
pub enum Pending {
    /// Remove this absolute path.
    Delete { path: String },
    /// End these programs, all called `name`.
    Kill { tasks: Vec<crate::scheduler::TaskId>, name: String },
}

/// An intent in words, for "did you want me to ...?".
pub fn describe(intent: &str) -> &'static str {
    match intent {
        "help" => "show what I can do",
        "delete_file" => "delete a file",
        "list_tasks" => "show what's running",
        "memory_status" => "check memory",
        "uptime" => "say how long KOS has been up",
        "time" => "tell you the time",
        "network_status" => "check the network",
        "ping" => "ping a host",
        "open_url" => "open a website",
        "list_files" => "list files",
        "diagnose" => "explain what went wrong",
        "setting" => "change a setting",
        "play_sound" => "play something",
        "stop_sound" => "stop the sound",
        "users" => "say who you're logged in as",
        "run_program" => "start a program",
        "kill_program" => "stop a program",
        _ => "do something I can't",
    }
}

fn slot<'a>(u: &'a Understanding, name: &str) -> Option<&'a str> {
    u.slots.iter().find(|(n, _)| n == name).map(|(_, v)| v.as_str())
}

/// Carries out what K-AI understood, or asks first if it's dangerous.
pub fn act(u: &Understanding, text: &str) -> Outcome {
    match u.intent.as_str() {
        "delete_file" => match slot(u, "path") {
            Some(path) => prepare_delete(path),
            None => Outcome::Done(String::from("Delete what? Name it, like `kai delete notes.txt`.")),
        },
        "kill_program" => match slot(u, "program") {
            Some(name) => prepare_kill(name),
            None => Outcome::Done(String::from("Stop which program? Name it, like `kai kill lua`.")),
        },
        "run_program" => match slot(u, "program") {
            Some(name) => start_program(name),
            None => Outcome::Done(String::from("Start which program? Name it, like `kai run lua` or `kai open paint`.")),
        },
        // "open paint" sounds like a website to the model: a name that's a
        // window or a program, and not an address, is started instead.
        "open_url" => match slot(u, "site").and_then(as_program) {
            Some(outcome) => outcome,
            None => Outcome::Done(answer(u, text)),
        },
        // "set dns to 1.1.1.1" sounds like the network to the model, which
        // learned DNS from "what's my dns".
        "network_status" if wants_change(text) && setting_key(text) == Some("net.dns") => {
            let value = text.to_ascii_lowercase().rsplit_once(" to ").map(|(_, v)| String::from(v.trim()));
            Outcome::Done(setting(Some("dns"), value.as_deref(), text))
        }
        _ => Outcome::Done(answer(u, text)),
    }
}

/// Whether `text` asks to change something rather than to see it.
fn wants_change(text: &str) -> bool {
    let lower = text.to_ascii_lowercase();
    lower.split(|c: char| !c.is_ascii_alphanumeric()).any(|w| matches!(w, "set" | "change" | "use" | "switch" | "reset" | "make"))
}

/// Carries out an action you said yes to.
pub fn run(action: Pending) -> String {
    match action {
        Pending::Delete { path } => match fs_call(FsRequest::Remove { cwd: String::from("/"), path: path.clone() }) {
            FsResponse::Ok => format!("Deleted {}.", path),
            FsResponse::Err(e) => format!("I couldn't delete {}: {:?}.", path, e),
            _ => String::from("The filesystem gave an unexpected answer."),
        },
        Pending::Kill { tasks, name } => {
            let failed: Vec<String> = tasks.iter()
                .filter_map(|&task| crate::process::kill(task).err().map(|e| format!("task {}: {}", task, e)))
                .collect();
            if failed.is_empty() {
                format!("Stopped {}.", name)
            } else {
                format!("I couldn't stop {}: {}.", name, failed.join(", "))
            }
        }
    }
}

fn answer(u: &Understanding, text: &str) -> String {
    match u.intent.as_str() {
        "help" => String::from(HELP),
        "list_tasks" => list_tasks(),
        "memory_status" => memory_status(),
        "uptime" => format!("KOS has been up for {}.", duration(timer::uptime_ms())),
        "time" => time(),
        "network_status" => network_status(),
        "ping" => match slot(u, "host") {
            Some(host) => ping(host),
            None => String::from("Ping what? Try `kai ping debian.org`."),
        },
        "open_url" => match slot(u, "site") {
            Some(site) => open_url(site),
            None => String::from("Open what? Try `kai open wikipedia`."),
        },
        "list_files" => list_files(slot(u, "path").unwrap_or(".")),
        "diagnose" => what_went_wrong(slot(u, "topic"), text),
        "setting" => setting(slot(u, "setting"), slot(u, "value"), text),
        "play_sound" => play_sound(slot(u, "sound"), text),
        "stop_sound" => stop_sound(),
        "users" => users(),
        _ => String::from("Sorry, that's not something I can do yet. Type `kai` to see what I can help with."),
    }
}

/// "2 hours 5 minutes", "3 minutes 12 seconds", "40 seconds".
fn duration(ms: u64) -> String {
    let s = ms / 1000;
    let plural = |n: u64, unit: &str| format!("{} {}{}", n, unit, if n == 1 { "" } else { "s" });
    match (s / 3600, s / 60 % 60, s % 60) {
        (0, 0, sec) => plural(sec, "second"),
        (0, min, sec) => format!("{} {}", plural(min, "minute"), plural(sec, "second")),
        (h, min, _) => format!("{} {}", plural(h, "hour"), plural(min, "minute")),
    }
}

/// "a, b and c".
fn and_list(items: &[String]) -> String {
    match items {
        [] => String::new(),
        [one] => one.clone(),
        [rest @ .., last] => format!("{} and {}", rest.join(", "), last),
    }
}

const MONTH_NAMES: [&str; 12] = ["January", "February", "March", "April", "May", "June", "July", "August",
    "September", "October", "November", "December"];
const DAY_NAMES: [&str; 7] = ["Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"];

/// "It's 20:54 on Tuesday, 27 October 2026 (03:54 UTC)."
fn time() -> String {
    use crate::drivers::rtc;
    let (Some(local), Some(unix)) = (rtc::local_now(), rtc::unix_time()) else {
        return format!("KOS has no clock chip, so I don't know the time. It's been up for {}.",
            duration(timer::uptime_ms()));
    };
    let mut answer = format!("It's {:02}:{:02} on {}, {} {} {}", local.hour, local.minute,
        DAY_NAMES[local.weekday as usize], local.day, MONTH_NAMES[local.month as usize - 1], local.year);
    // Mention UTC too when local time isn't UTC.
    if rtc::utc_offset() != 0 {
        let utc = rtc::DateTime::from_unix(unix as i64);
        answer.push_str(&format!(" ({:02}:{:02} UTC)", utc.hour, utc.minute));
    }
    answer.push('.');
    answer
}

fn list_tasks() -> String {
    let mut tasks = crate::scheduler::tasks();
    tasks.sort_by(|a, b| b.cpu_percent.cmp(&a.cpu_percent));
    let busy: Vec<String> = tasks.iter().filter(|t| t.cpu_percent > 0).take(3)
        .map(|t| format!("{} ({}%)", t.name, t.cpu_percent)).collect();
    let names: Vec<String> = tasks.iter().map(|t| t.name.clone()).collect();
    let busiest = if busy.is_empty() {
        String::from("None of them has used a noticeable share of the CPU.")
    } else {
        format!("Busiest since boot: {}.", and_list(&busy))
    };
    let programs = crate::process::list();
    let running = if programs.is_empty() {
        String::from("No programs are running.")
    } else {
        let list: Vec<String> = programs.iter().map(|p| {
            let name = tasks.iter().find(|t| t.id == p.task).map_or("?", |t| program_name(&t.name));
            format!("{} (task {}, {}, {:.1} MiB)", name, p.task, crate::users::name_of(p.uid), p.memory as f32 / (1024.0 * 1024.0))
        }).collect();
        format!("Programs: {}.", and_list(&list))
    };
    format!("{} There are {} tasks: {}. {} Core 0 has been idle {}% of the time.",
        running, tasks.len(), and_list(&names), busiest, crate::scheduler::idle_percent())
}

fn memory_status() -> String {
    let (_, free, total) = crate::mm::allocator::ALLOCATOR.heap_remaining();
    let mib = |b: u64| b as f32 / (1024.0 * 1024.0);
    let used = (total - free) * 100 / total.max(1);
    format!("The kernel heap has {:.1} MiB free of {:.1} MiB ({}% used).", mib(free), mib(total), used)
}

fn network_status() -> String {
    let st = crate::net::status();
    if !st.device {
        return String::from("There's no network device, so KOS is offline.");
    }
    let Some(address) = st.address else {
        return String::from("The network card is there, but DHCP hasn't given KOS an address yet.");
    };
    let gateway = st.gateway.map_or(String::from("none"), |g| g.to_string());
    let dns: Vec<String> = st.dns.iter().map(|d| d.to_string()).collect();
    format!("You're connected: address {}, gateway {}, DNS {}.", address, gateway,
        if dns.is_empty() { String::from("none") } else { and_list(&dns) })
}

fn ping(host: &str) -> String {
    match crate::net::ping(host).wait() {
        Ok(ms) => format!("{} replied in {} ms.", host, ms),
        Err(e) => format!("{} didn't reply: {}.", host, e),
    }
}

/// Turns what was said ("wikipedia", "debian.org", a URL) into a URL.
fn site_url(site: &str) -> String {
    let lower = site.to_ascii_lowercase();
    let name = lower.trim_start_matches("the ").trim_end_matches(" website").trim_end_matches(" site");
    if let Some((_, url)) = SITES.iter().find(|(n, _)| *n == lower || *n == name) {
        return String::from(*url);
    }
    if site.contains("://") {
        return String::from(site);
    }
    if site.contains('.') && !site.contains(' ') {
        return format!("https://{}", site);
    }
    // Not a known name or an address: search the small web for it.
    let query: String = site.chars().map(|c| if c == ' ' { '+' } else { c }).collect();
    format!("https://wiby.me/?q={}", query)
}

fn open_url(site: &str) -> String {
    let url = site_url(site);
    let browser = crate::ui::apps::browser::Browser::with_url(Some(&url));
    crate::ui::window::open_app(Box::new(browser));
    format!("Opening {} in the Browser.", url)
}

fn list_files(path: &str) -> String {
    let cwd = crate::shell::fs::current_cwd();
    let request = FsRequest::List { cwd: cwd.clone(), path: String::from(path) };
    // Name the folder the way you'd say it, not as ".".
    let path = if path == "." { format!("The current folder ({})", cwd) } else { String::from(path) };
    let path = path.as_str();
    match fs_call(request) {
        FsResponse::Listing(entries) => {
            let names: Vec<String> = entries.iter()
                .filter(|e| !e.name.starts_with('.'))
                .map(|e| format!("{}{}", e.name, if e.is_dir { "/" } else { "" }))
                .collect();
            match names.len() {
                0 => format!("{} is empty.", path),
                n if n <= 20 => format!("{} has {}: {}.", path, plural_items(n), and_list(&names)),
                n => format!("{} has {}; the first 20: {}.", path, plural_items(n), names[..20].join(", ")),
            }
        }
        FsResponse::Err(e) => format!("I couldn't list {}: {:?}.", path, e),
        _ => String::from("The filesystem gave an unexpected answer."),
    }
}

/// `path` made absolute against `cwd`, with `.` and `..` worked out.
fn absolute(cwd: &str, path: &str) -> String {
    let joined = if path.starts_with('/') { String::from(path) } else { format!("{}/{}", cwd, path) };
    let mut parts: Vec<&str> = Vec::new();
    for part in joined.split('/') {
        match part {
            "" | "." => {}
            ".." => { parts.pop(); }
            p => parts.push(p),
        }
    }
    format!("/{}", parts.join("/"))
}

/// Checks a delete is possible, then asks. Nothing is removed here.
fn prepare_delete(path: &str) -> Outcome {
    let full = absolute(&crate::shell::fs::current_cwd(), path);
    if full == "/" {
        return Outcome::Done(String::from("I won't delete the whole disk."));
    }
    // Look for it in its folder first, so the question is about something
    // real (and a misheard path ends here instead of in a yes/no).
    let (parent, name) = full.rsplit_once('/').unwrap();
    let parent = if parent.is_empty() { "/" } else { parent };
    let entries = match fs_call(FsRequest::List { cwd: String::from("/"), path: String::from(parent) }) {
        FsResponse::Listing(entries) => entries,
        _ => return Outcome::Done(format!("There's no folder {}, so there's nothing to delete.", parent)),
    };
    // FAT names ignore case.
    let Some(entry) = entries.iter().find(|e| e.name.eq_ignore_ascii_case(name)) else {
        return Outcome::Done(format!("There's no file or folder called {}.", full));
    };
    let what = if entry.is_dir { "the folder" } else { "the file" };
    Outcome::Confirm {
        question: format!("Delete {} {}? This can't be undone.", what, full),
        action: Pending::Delete { path: full },
    }
}

fn plural_items(n: usize) -> String {
    format!("{} item{}", n, if n == 1 { "" } else { "s" })
}

// ---- settings ----------------------------------------------------------------

/// What people call each setting, most specific first ("clock seconds"
/// before "clock"). A word matches anywhere in what was said.
const SETTING_WORDS: &[(&[&str], &str)] = &[
    // First: an address like 192.168.1.24 has "24" in it.
    (&["dns", "name server", "nameserver"], "net.dns"),
    (&["volume", "loud", "quiet", "soft", "mute", "sound"], "sound.volume"),
    (&["wallpaper", "background", "backdrop"], "desktop.wallpaper"),
    (&["resolution", "screen size", "display size", "screen mode", "screen"], "display.resolution"),
    (&["time zone", "timezone", "utc", "offset"], "clock.utc_offset"),
    (&["second"], "clock.seconds"),
    (&["date"], "clock.date"),
    (&["12", "24", "hour", "am/pm", "clock"], "clock.format"),
    (&["logo"], "desktop.logo"),
    (&["computer name", "hostname", "host name", "machine name"], "system.hostname"),
    (&["double", "click", "mouse"], "mouse.double_click"),
    (&["home page", "homepage", "start page", "browser"], "browser.home"),
];

/// The setting `text` talks about: a key itself, or a word for one.
pub fn setting_key(text: &str) -> Option<&'static str> {
    let lower = text.trim().to_ascii_lowercase();
    if let Some(i) = crate::settings::find(&lower) {
        return Some(crate::settings::ALL[i].key);
    }
    SETTING_WORDS.iter().find(|(words, _)| words.iter().any(|w| lower.contains(w))).map(|(_, key)| *key)
}

/// Which way a word moves a setting: Some(true) up/on, Some(false) down/off.
fn direction(text: &str) -> Option<bool> {
    let lower = text.to_ascii_lowercase();
    let has = |words: &[&str]| lower.split(|c: char| !c.is_ascii_alphanumeric()).any(|w| words.contains(&w));
    // "too loud" means quieter.
    if lower.contains("too loud") || lower.contains("too big") || lower.contains("too fast") || lower.contains("too bright") {
        return Some(false);
    }
    if lower.contains("too quiet") || lower.contains("too soft") || lower.contains("too small") || lower.contains("too slow") {
        return Some(true);
    }
    if has(&["up", "louder", "higher", "bigger", "more", "increase", "raise", "next", "faster"]) {
        Some(true)
    } else if has(&["down", "quieter", "softer", "lower", "smaller", "less", "decrease", "reduce", "previous", "slower"]) {
        Some(false)
    } else {
        None
    }
}

/// What was said as a value, in the form `settings::normalize` takes:
/// "80%" -> "80", "1920 by 1080" -> "1920x1080", "the ocean one" -> "ocean".
pub fn setting_value(s: &crate::settings::Setting, said: &str) -> String {
    use crate::settings::Kind;
    let lower = said.trim().to_ascii_lowercase();
    let lower = lower.trim_start_matches("the ").trim_end_matches(" one").trim();
    match &s.kind {
        Kind::Number { min, max, .. } => match lower {
            "max" | "maximum" | "full" | "all the way up" => max.to_string(),
            "min" | "minimum" | "zero" | "none" => min.to_string(),
            "half" => ((min + max) / 2).to_string(),
            _ => String::from(lower.trim_end_matches("percent").trim_end_matches('%').trim()),
        },
        Kind::Choice(choices) => {
            let squeezed = lower.replace(" by ", "x").replace(" x ", "x").replace(' ', "").replace("hour", "h").replace("-h", "h");
            choices.iter().find(|c| squeezed.contains(&c.to_ascii_lowercase())).map_or(squeezed.clone(), |c| String::from(*c))
        }
        Kind::Offset if lower == "utc" || lower == "gmt" => String::from("+00:00"),
        Kind::Switch if matches!(lower, "show" | "shown" | "visible" | "enable" | "enabled") => String::from("on"),
        Kind::Switch if matches!(lower, "hide" | "hidden" | "disable" | "disabled") => String::from("off"),
        _ => String::from(lower),
    }
}

/// Every setting's label, for "I can change: ...".
fn setting_labels() -> String {
    let labels: Vec<String> = crate::settings::ALL.iter().map(|s| spoken(s.label)).collect();
    and_list(&labels)
}

/// A setting's label mid-sentence: "Volume" -> "volume", but "DNS
/// server list" keeps its capitals.
fn spoken(label: &str) -> String {
    let mut chars = label.chars();
    match (chars.next(), chars.next()) {
        (Some(first), Some(second)) if second.is_ascii_lowercase() => format!("{}{}", first.to_ascii_lowercase(), &label[1..]),
        _ => String::from(label),
    }
}

/// What a setting can be, in words.
fn setting_range(s: &crate::settings::Setting) -> String {
    use crate::settings::Kind;
    match &s.kind {
        Kind::Choice(choices) => format!("one of {}", choices.join(", ")),
        Kind::Switch => String::from("on or off"),
        Kind::Number { min, max, unit, .. } => format!("{} to {}{}", min, max, unit),
        Kind::Offset => String::from("auto, or an offset like +01:00"),
        Kind::Text { .. } => String::from("any text"),
        Kind::Font => format!("one of {}", crate::ui::font::available().join(", ")),
    }
}

fn setting(name: Option<&str>, value: Option<&str>, text: &str) -> String {
    use crate::settings::{self, ALL};
    // The model sometimes tags the wrong word ("its" in "its too loud"),
    // so a setting named anywhere in what was said counts too.
    let key = match name {
        Some(name) => match setting_key(name).or_else(|| setting_key(text)) {
            Some(key) => key,
            None => return format!("There's no {} setting. I can change the {}.", bare(name), setting_labels()),
        },
        None => match setting_key(text) {
            Some(key) => key,
            // "settings": all of them.
            None => {
                let all: Vec<String> = ALL.iter().map(|s| format!("{} is {}", spoken(s.label), shown(&settings::get(s.key)))).collect();
                return format!("Your settings: {}. Say something like `kai wallpaper ocean`, or open the Settings window.", and_list(&all));
            }
        },
    };
    let s = &ALL[settings::find(key).unwrap()];
    let now = settings::get(key);
    let lower = text.to_ascii_lowercase();
    let wanted: Option<Option<String>> = if lower.contains("reset") || lower.contains("default") || lower.contains("restore") {
        Some(None)
    } else if lower.split(|c: char| !c.is_ascii_alphanumeric()).any(|w| w == "mute") && key == "sound.volume" {
        Some(Some(String::from("0")))
    } else if let Some(v) = value.filter(|v| direction(v).is_none() || matches!(s.kind, settings::Kind::Switch)) {
        Some(Some(setting_value(s, v)))
    } else if let Some(up) = value.and_then(direction).or_else(|| direction(text)) {
        Some(settings::step(s, &now, up))
    } else {
        None
    };
    match wanted {
        None => format!("The {} is {}. {}; it can be {}.", spoken(s.label), shown(&now), s.help, setting_range(s)),
        Some(Some(v)) if v == now => format!("The {} is already {}.", spoken(s.label), shown(&now)),
        Some(v) => match settings::set(key, v.as_deref()) {
            Ok(set) => format!("The {} is now {}.", spoken(s.label), shown(&set)),
            Err(e) => format!("I couldn't change the {}: {}.", spoken(s.label), e),
        },
    }
}

/// A setting's value as said: "empty" for nothing.
fn shown(value: &str) -> &str {
    if value.is_empty() { "empty" } else { value }
}

// ---- sound -------------------------------------------------------------------

/// Tunes K-AI knows by name, in `sound::play`'s notation.
const TUNES: &[(&str, &str)] = &[
    ("ode to joy", "T150 O4 L4 E E F G G F E D C C D E E. D8 D2"),
    ("twinkle twinkle", "T140 O4 L4 C C G G A A G2 F F E E D D C2"),
    ("scale", "T180 O4 L8 C D E F G A B > C4"),
    ("fanfare", "T160 O4 L8 C E G > C4. < G8 > C2"),
];
/// Where `make disk` puts sound files.
const SOUNDS_DIR: &str = "/sounds";

/// What to play for what was said: a tune's notes, or a WAV file's path.
pub enum Playable {
    Tune(&'static str, &'static str),
    File(String),
    Beep,
}

/// Finds what `said` names: a tune, a .wav path, or a name in /sounds.
/// `in_sounds` says whether /sounds has a file (lower case, with .wav).
pub fn playable(said: &str, in_sounds: impl Fn(&str) -> bool) -> Option<Playable> {
    let lower = said.trim().to_ascii_lowercase();
    let name = lower.trim_start_matches("the ").trim_start_matches("a ");
    let name = name.trim_end_matches(" song").trim_end_matches(" tune").trim_end_matches(" sound").trim();
    if matches!(name, "beep" | "a beep" | "ding" | "noise") {
        return Some(Playable::Beep);
    }
    if let Some((tune, notes)) = TUNES.iter().find(|(t, _)| name == *t || name.starts_with(t) || t.starts_with(name) && name.len() >= 4) {
        return Some(Playable::Tune(tune, notes));
    }
    let said = said.trim();
    if said.contains('/') {
        return Some(Playable::File(String::from(said)));
    }
    let file = if crate::sound::is_wav_path(name) { String::from(name) } else { format!("{}.wav", name.replace(' ', "_")) };
    in_sounds(&file).then(|| Playable::File(format!("{}/{}", SOUNDS_DIR, file)))
}

/// The .wav files in /sounds.
fn sound_files() -> Vec<String> {
    match fs_call(FsRequest::List { cwd: String::from("/"), path: String::from(SOUNDS_DIR) }) {
        FsResponse::Listing(entries) => entries.into_iter()
            .filter(|e| !e.is_dir && crate::sound::is_wav_path(&e.name))
            .map(|e| e.name.to_ascii_lowercase())
            .collect(),
        _ => Vec::new(),
    }
}

fn play_sound(said: Option<&str>, text: &str) -> String {
    if !crate::sound::available() {
        return String::from("There's no sound device, so I can't play anything.");
    }
    let files = sound_files();
    // "play some music": the model can tag "some" as the sound's name.
    let generic = |s: &str| matches!(s.trim().to_ascii_lowercase().as_str(),
        "a" | "some" | "any" | "more" | "music" | "some music" | "song" | "a song" | "tune" | "a tune" | "something" | "anything");
    // When the model tags nothing, what follows "play" is the name.
    let after_play = || {
        let lower = text.to_ascii_lowercase();
        let i = lower.find("play ")? + 5;
        let rest = text[i..].trim().trim_end_matches(|c: char| c == '?' || c == '!' || c == '.');
        let rest = rest.trim_end_matches(" please").trim_end_matches(" for me").trim();
        (!rest.is_empty()).then_some(rest)
    };
    let what = match said.or_else(after_play).filter(|s| !generic(s)) {
        Some(said) => playable(said, |f| files.iter().any(|n| n == f)),
        None if ["beep", "ding", "noise"].iter().any(|w| text.to_ascii_lowercase().contains(w)) => Some(Playable::Beep),
        None => Some(Playable::Tune(TUNES[0].0, TUNES[0].1)),
    };
    let result = match what {
        Some(Playable::Beep) => crate::sound::beep().map(|_| String::from("Beep!")),
        Some(Playable::Tune(name, notes)) => crate::sound::play(notes).map(|_| format!("Playing {}. `kai stop` stops it.", name)),
        Some(Playable::File(path)) => crate::sound::play_file(&crate::shell::fs::current_cwd(), &path)
            .map(|_| format!("Playing {}. `kai stop` stops it.", path)),
        None => {
            let tunes: Vec<String> = TUNES.iter().map(|(t, _)| String::from(*t)).collect();
            let names: Vec<String> = files.iter().map(|f| String::from(f.trim_end_matches(".wav"))).collect();
            return format!("I don't know a sound called {}. I can play {}{}, or any .wav file by its path.",
                said.unwrap_or(""), and_list(&tunes), if names.is_empty() { String::new() } else { format!(", {}", and_list(&names)) });
        }
    };
    result.unwrap_or_else(|e| format!("I couldn't play that: {}.", e))
}

fn stop_sound() -> String {
    if !crate::sound::busy() {
        return String::from("Nothing's playing.");
    }
    match crate::sound::stop() {
        Ok(()) => String::from("Stopped."),
        Err(e) => format!("I couldn't stop it: {}.", e),
    }
}

// ---- accounts ----------------------------------------------------------------

fn users() -> String {
    use crate::users;
    if !users::logged_in() {
        return String::from("Nobody is logged in yet.");
    }
    let me = users::session_uid();
    let root = if me == users::ROOT { " That's the administrator account, so you can do anything." } else { "" };
    let others: Vec<String> = users::all().into_iter().filter(|a| a.uid != me).map(|a| a.name).collect();
    let rest = match others.len() {
        0 => String::from(" There are no other accounts."),
        _ => format!(" The other accounts are {}.", and_list(&others)),
    };
    format!("You're logged in as {} (uid {}).{}{}", users::name_of(me), me, root, rest)
}

// ---- programs ----------------------------------------------------------------

/// A task's name as a program's name: "/bin/lua.elf.b64" -> "lua".
fn program_name(task_name: &str) -> &str {
    let base = task_name.rsplit('/').next().unwrap_or(task_name);
    base.split('.').next().unwrap_or(base)
}

/// What was said as a program's name: "the Erlang shell" -> "erl".
pub fn program_word(said: &str) -> String {
    let lower = said.trim().to_ascii_lowercase();
    let mut name = lower.trim_start_matches("the ").trim_start_matches("a ").trim_start_matches("an ").trim();
    for tail in [" program", " app", " application", " process", " task", " window", " command", " repl", " shell", " interpreter", " prompt"] {
        name = name.trim_end_matches(tail).trim();
    }
    String::from(match name {
        "erlang" => "erl",
        "elixir shell" | "interactive elixir" => "iex",
        "c compiler" | "tinycc" | "tiny c" => "tcc",
        "kos shell" => "ksh",
        "task manager" | "taskmanager" | "processes" => "task manager",
        other => other,
    })
}

/// "open paint": a desktop window or a program, if `said` names one.
fn as_program(said: &str) -> Option<Outcome> {
    if said.contains('.') || said.contains('/') {
        return None;
    }
    let name = program_word(said);
    if let Some(window) = crate::ui::wm::open_menu_app(&name) {
        return Some(Outcome::Done(format!("Opening {}.", window)));
    }
    crate::shell::fs::find_command(&name).map(|path| Outcome::Run { name, path })
}

fn start_program(said: &str) -> Outcome {
    // "open openbsd.org" is a website, not a program.
    if said.contains("://") || (said.contains('.') && !said.contains(' ') && !said.starts_with('/') && !said.contains(".elf")) {
        return Outcome::Done(open_url(said));
    }
    as_program(said).unwrap_or_else(|| {
        Outcome::Done(format!("There's no program called {} in /bin or /programs, and no window by that name.", program_word(said)))
    })
}

/// Checks a program by that name is running, then asks. Nothing is
/// stopped here.
fn prepare_kill(said: &str) -> Outcome {
    let name = program_word(said);
    let tasks = crate::scheduler::tasks();
    let running: Vec<crate::scheduler::TaskId> = crate::process::list().iter()
        .filter(|p| tasks.iter().any(|t| t.id == p.task && program_name(&t.name).eq_ignore_ascii_case(&name)))
        .map(|p| p.task)
        .collect();
    if running.is_empty() {
        if tasks.iter().any(|t| t.name.eq_ignore_ascii_case(&name)) {
            return Outcome::Done(format!("{} is part of the kernel, not a program, so I can't stop it.", name));
        }
        return Outcome::Done(format!("No program called {} is running. `kai what's running?` lists them.", name));
    }
    let what = if running.len() == 1 { format!("{} (task {})", name, running[0]) } else { format!("all {} copies of {}", running.len(), name) };
    Outcome::Confirm {
        question: format!("Stop {}? Anything it hasn't saved is lost.", what),
        action: Pending::Kill { tasks: running, name },
    }
}

// ---- what went wrong -------------------------------------------------------

// "What went wrong?": K-AI reads the kernel log and explains the problems
// in it. No model is involved past understanding the question; this is
// plain code, so it says the same thing every time.
//
// 1. Take the warnings and errors from the log's ring buffer: the ones
//    since you last asked, or all of them for a topic like "the network".
// 2. Group repeats. Each message becomes a template, with anything that
//    has a digit in it (counts, addresses, IPs) replaced by `#`, so
//    "sector 12 failed" and "sector 40 failed" are the same problem.
// 3. Rank: errors before warnings, then the most frequent, then the most
//    recent.
// 4. Explain the ones KOS knows about, and check live state where it helps.

/// How many problems the answer lists.
const SHOWN: usize = 5;

/// When you last asked what went wrong (ms since boot; 0 means never).
static LAST_ASKED: AtomicU64 = AtomicU64::new(0);

/// What people call a part of KOS, and the log targets it covers.
const TOPICS: &[(&[&str], &[&str])] = &[
    (&["tls", "https", "ssl", "cert", "secure"], &["net::tls", "embedded_tls"]),
    (&["net", "internet", "wifi", "wi-fi", "connect", "dhcp", "dns", "ping", "ethernet"],
        &["net", "smoltcp", "drivers::virtio::net"]),
    (&["web", "browser", "site", "page", "http", "download"], &["net", "embedded_tls", "ui::apps::browser"]),
    (&["disk", "file", "folder", "fat", "storage", "save"], &["filesys", "drivers::virtio::blk"]),
    (&["mem", "ram", "heap"], &["mm"]),
    (&["screen", "display", "graphic", "gpu", "window", "desktop"], &["drivers::virtio::gpu", "drivers::display", "drivers::ramfb", "ui"]),
    (&["mouse", "keyboard", "input", "typing", "usb"], &["drivers::input", "drivers::virtio::input", "drivers::usb"]),
    (&["program", "app", "process", "elf", "erlang", "elixir", "iex", "beam", "lua", "tcc", "ssh", "pipe"],
        &["loader", "process", "syscall", "fd", "arch::exceptions"]),
    (&["random", "rand"], &["rand"]),
    (&["sound", "audio", "music", "speaker", "volume", "beep", "song"], &["sound", "drivers::virtio::snd"]),
    (&["setting", "preference", "option", "config"], &["settings"]),
    (&["login", "logging", "password", "user", "account"], &["users", "ui::apps::login"]),
    (&["opengl", "shader", "kos-gl", "3d"], &["drivers::virtio::kgl"]),
    (&["sd", "emmc", "raspberry", "cm5", "pi5", "firmware", "mailbox"],
        &["drivers::sdhci", "drivers::mailbox", "drivers::rng200"]),
];

/// Known problems: (target prefix, words in the message, what it means).
const KNOWN: &[(&str, &str, &str)] = &[
    ("net::tls", "can't read", "TLS has no root certificates, so no https site can be trusted. `make disk` puts them in /.kos/certs."),
    ("net::tls", "is damaged", "The root certificate bundle in /.kos/certs is corrupt. Rebuild it with `make disk`."),
    ("net::tls", "clock says", "A site's certificate isn't valid at the time KOS's clock shows. Either the clock is wrong (`date` shows it) or the certificate really has expired."),
    ("net::tls", "clock right", "A site's certificate isn't valid at the time KOS's clock shows. Either the clock is wrong (`date` shows it) or the certificate really has expired."),
    ("net::tls", "no clock", "KOS has no clock, so it can't tell whether a site's certificate has expired. https still works, but an expired certificate is trusted too."),
    ("net::tls", "certificate", "The site's certificate couldn't be verified: its root CA may be missing from /.kos/certs, or the site uses a cipher KOS doesn't support."),
    ("net::tls", "read failed", "The secure connection broke while the page was downloading."),
    ("net", "timed out", "A web request got no answer in time. The site may be slow or down; `kai ping <host>` checks."),
    ("net", "lost dhcp", "KOS lost its network address. It usually gets one back by itself."),
    ("drivers::virtio", "legacy", "QEMU attached an old-style virtio device. Add disable-legacy=on to its -device line."),
    ("drivers::virtio::blk", "read-only", "The disk is attached read-only, so nothing can be saved."),
    ("drivers::virtio::blk", "failed", "The disk failed a request, so a file may not have been read or saved."),
    ("drivers::virtio::blk", "timed out", "The disk stopped answering, so a file may not have been read or saved."),
    ("filesys", "no block device", "KOS found no disk, so there are no files. Run with disk.img attached."),
    ("filesys", "no fat boot signature", "The disk isn't FAT formatted. Recreate it with `make disk`."),
    ("mm", "out of heap", "The kernel ran out of heap memory. Something may be leaking."),
    ("mm", "out of page frames", "KOS ran out of physical memory."),
    ("", "program fault", "A program crashed: it touched memory it shouldn't have, so KOS stopped it."),
    ("", "kernel fault", "The kernel itself crashed. That's a bug in KOS."),
    ("syscall", "unknown", "A program asked the kernel for something it doesn't have, often because it was built for a different version of KOS."),
    ("drivers::virtio::gpu", "", "The graphics device had trouble, so the screen may not update properly."),
    ("rand", "rndr", "This CPU has no hardware random numbers, so KOS uses a weaker source."),
    ("drivers::virtio::snd", "", "The sound device didn't do what KOS asked, so sound may not play."),
    ("settings", "unknown setting", "/.kos/settings names a setting KOS doesn't have; that line is ignored."),
    ("settings", "", "A line in /.kos/settings has a value KOS can't use, so that setting is at its default. `settings` shows them all."),
    ("fd", "writing back", "A file a program wrote couldn't be saved to the disk when it was closed."),
    ("loader", "", "A program couldn't be started: it may be missing, not a KOS program, or too big."),
    ("drivers::virtio::kgl", "", "The kos-gl graphics device had trouble, so 3D programs may not draw. It needs KOS's own QEMU (`make qemu`)."),
    ("drivers::sdhci", "no card", "There's no SD card in the slot."),
    ("drivers::sdhci", "failed", "The SD card or eMMC failed a request, so a file may not have been read or saved."),
    ("drivers::sdhci", "", "The SD card or eMMC didn't start properly, so KOS may have no disk."),
    ("drivers::mailbox", "no answer", "The Pi's firmware didn't answer, so the screen or clock settings it handles may be missing."),
    ("drivers::mailbox", "answered", "The Pi's firmware refused a request. If it was for the screen, check the HDMI cable is in HDMI0."),
    ("drivers::usb", "hubs aren't supported", "A USB hub is plugged in; KOS can't use devices behind hubs yet, so plug the keyboard and mouse straight into the computer."),
    ("drivers::usb", "can't reach memory", "The USB controller can't reach KOS's memory, so no USB keyboard or mouse will work. That's a bug in KOS's USB driver for this machine."),
    ("drivers::usb", "", "A USB device didn't set up properly; unplugging it and plugging it back in tries again."),
    ("drivers::rng200", "", "The Pi's hardware random number generator gave nothing, so KOS uses a weaker source."),
];

/// One problem: every record with the same target and template.
struct Problem<'a> {
    target: &'a str,
    template: String,
    level: Level,
    count: usize,
    last_ms: u64,
    /// The most recent message, as logged.
    example: &'a str,
}

/// `target` is `prefix` or inside it (`net` covers `net::tls`).
fn under(target: &str, prefix: &str) -> bool {
    target.strip_prefix(prefix).is_some_and(|rest| rest.is_empty() || rest.starts_with("::"))
}

/// "sector 12 of 0x4000 failed" -> "sector # of # failed".
fn template(msg: &str) -> String {
    let words: Vec<&str> = msg.split(' ')
        .map(|w| if w.bytes().any(|b| b.is_ascii_digit()) { "#" } else { w })
        .collect();
    words.join(" ")
}

fn explain(p: &Problem) -> Option<&'static str> {
    let msg = p.example.to_ascii_lowercase();
    KNOWN.iter()
        .find(|(prefix, words, _)| (prefix.is_empty() || under(p.target, prefix)) && msg.contains(words))
        .map(|(_, _, why)| *why)
}

/// "40s ago", "3 min ago", "2 h ago".
fn ago(ms: u64) -> String {
    let s = timer::uptime_ms().saturating_sub(ms) / 1000;
    match s {
        0..60 => format!("{}s ago", s),
        60..3600 => format!("{} min ago", s / 60),
        _ => format!("{} h ago", s / 3600),
    }
}

/// The first word in `text` that names a part of KOS, and the log targets
/// that part covers: "the networking" -> ("networking", net...). A word
/// counts if it starts with one of the topic's words, so "program" isn't
/// "ram".
fn known_topic(text: &str) -> Option<(&str, &'static [&'static str])> {
    text.split(|c: char| !c.is_ascii_alphanumeric() && c != '-').filter(|w| !w.is_empty()).find_map(|word| {
        let lower = word.to_ascii_lowercase();
        TOPICS.iter().find(|(keys, _)| keys.iter().any(|k| lower.starts_with(k))).map(|(_, targets)| (word, *targets))
    })
}

/// A topic without its "the" or "my"; empty if that's all it was (the
/// model sometimes tags just "the" in "the clock").
fn bare(topic: &str) -> &str {
    let mut t = topic.trim();
    for article in ["the", "my", "a", "an", "this", "that", "it"] {
        if t.eq_ignore_ascii_case(article) {
            return "";
        }
        if t.len() > article.len() && t.as_bytes()[article.len()] == b' ' && t[..article.len()].eq_ignore_ascii_case(article) {
            t = t[article.len()..].trim_start();
        }
    }
    t
}

/// Groups records into problems, worst first.
fn problems<'a>(records: &[&'a Snapshot]) -> Vec<Problem<'a>> {
    let mut out: Vec<Problem> = Vec::new();
    for r in records {
        let t = template(&r.msg);
        match out.iter_mut().find(|p| p.target == r.target && p.template == t) {
            Some(p) => {
                p.count += 1;
                p.level = p.level.min(r.level);
                p.last_ms = r.time_ms;
                p.example = &r.msg;
            }
            None => out.push(Problem { target: &r.target, template: t, level: r.level, count: 1, last_ms: r.time_ms, example: &r.msg }),
        }
    }
    out.sort_by(|a, b| a.level.cmp(&b.level).then(b.count.cmp(&a.count)).then(b.last_ms.cmp(&a.last_ms)));
    out
}

/// K-AI's answer to "what went wrong (with \<topic\>)?". `text` is what was
/// typed: when the model found no topic, a part of KOS named anywhere in
/// it is the topic (the model misses topics in words it hasn't seen).
fn what_went_wrong(topic: Option<&str>, text: &str) -> String {
    let all = klog::records(Level::Warn);
    let topic = topic.map(str::trim).filter(|t| !bare(t).is_empty()).or_else(|| known_topic(text).map(|(word, _)| word));
    let targets = topic.and_then(known_topic).map(|(_, targets)| targets);

    let (records, scope): (Vec<&Snapshot>, String) = match topic {
        // About a topic: everything still in the log, from the parts of
        // KOS it covers (or, for one KOS doesn't know, that mention it).
        Some(topic) => {
            let lower = bare(topic).to_ascii_lowercase();
            let lower = lower.as_str();
            let records = match targets {
                Some(targets) => all.iter().filter(|r| targets.iter().any(|t| under(&r.target, t))).collect(),
                None => all.iter().filter(|r| r.target.contains(lower) || r.msg.to_ascii_lowercase().contains(lower)).collect(),
            };
            (records, format!("with {}", topic))
        }
        // In general: what's new since you last asked.
        None => {
            let since = LAST_ASKED.swap(timer::uptime_ms(), Ordering::Relaxed);
            let scope = if since == 0 { String::from("since KOS started") } else { format!("since you last asked, {}", ago(since)) };
            (all.iter().filter(|r| r.time_ms > since).collect(), scope)
        }
    };

    let problems = problems(&records);
    let mut answer = match problems.len() {
        0 => format!("Nothing has gone wrong {}.", scope),
        1 => format!("I found 1 problem {}:", scope),
        n => format!("I found {} problems {}:", n, scope),
    };
    for (i, p) in problems.iter().take(SHOWN).enumerate() {
        let level = if p.level == Level::Error { "error" } else { "warning" };
        let times = if p.count == 1 { String::new() } else { format!("{} times, ", p.count) };
        answer.push_str(&format!("\n  {}. {} in {} ({}last {}): {}", i + 1, level, p.target, times, ago(p.last_ms), p.example));
        if let Some(why) = explain(p) {
            answer.push_str(&format!("\n     {}", why));
        }
    }
    if problems.len() > SHOWN {
        answer.push_str(&format!("\n  ...and {} more. `dmesg` shows the whole log.", problems.len() - SHOWN));
    }

    // Live state, for the parts of KOS that have it.
    let net = targets.is_some_and(|t| t.contains(&"net"))
        || problems.iter().take(SHOWN).any(|p| under(p.target, "net"));
    if net {
        answer.push_str(&format!("\nRight now: {}", network_status()));
    }
    if targets.is_some_and(|t| t.contains(&"mm")) {
        answer.push_str(&format!("\nRight now: {}", memory_status()));
    }

    // Only warnings and errors are kept by default. If the topic's part of
    // KOS isn't logging its details, say how to turn them on.
    if let Some(target) = targets.map(|t| t[0]) {
        if klog::level_for(target) < LevelFilter::Debug {
            answer.push_str(&format!("\nFor more detail, run `log {} debug`, make it happen again, and ask me again.", target));
        }
    }
    answer
}

#[cfg(feature = "test")]
pub mod tests {
    use super::*;
    use crate::settings::{find, ALL};

    fn test_kai_names_settings() {
        assert_eq!(setting_key("the volume"), Some("sound.volume"));
        assert_eq!(setting_key("its too loud"), Some("sound.volume"));
        assert_eq!(setting_key("background"), Some("desktop.wallpaper"));
        assert_eq!(setting_key("screen resolution"), Some("display.resolution"));
        assert_eq!(setting_key("time zone"), Some("clock.utc_offset"));
        assert_eq!(setting_key("clock seconds"), Some("clock.seconds"));
        assert_eq!(setting_key("12 hour clock"), Some("clock.format"));
        assert_eq!(setting_key("desktop.logo"), Some("desktop.logo"));
        assert_eq!(setting_key("brightness"), None);
        assert_eq!(setting_key("set dns to 192.168.1.24"), Some("net.dns"));
    }

    fn test_kai_reads_setting_values() {
        let s = |key: &str| &ALL[find(key).unwrap()];
        assert_eq!(setting_value(s("sound.volume"), "80%"), "80");
        assert_eq!(setting_value(s("sound.volume"), "80 percent"), "80");
        assert_eq!(setting_value(s("sound.volume"), "max"), "100");
        assert_eq!(setting_value(s("display.resolution"), "1920 by 1080"), "1920x1080");
        assert_eq!(setting_value(s("desktop.wallpaper"), "the ocean one"), "ocean");
        assert_eq!(setting_value(s("clock.format"), "12 hour"), "12h");
        assert_eq!(setting_value(s("clock.utc_offset"), "UTC"), "+00:00");
        assert_eq!(direction("turn it down"), Some(false));
        assert_eq!(direction("its too loud"), Some(false));
        assert_eq!(direction("louder please"), Some(true));
        assert_eq!(direction("ocean"), None);
    }

    fn test_kai_finds_sounds() {
        let has = |f: &str| f == "chime.wav";
        assert!(matches!(playable("chime", has), Some(Playable::File(p)) if p == "/sounds/chime.wav"));
        assert!(matches!(playable("the chime sound", has), Some(Playable::File(p)) if p == "/sounds/chime.wav"));
        assert!(matches!(playable("/files/a.wav", has), Some(Playable::File(p)) if p == "/files/a.wav"));
        assert!(matches!(playable("Ode to Joy", has), Some(Playable::Tune("ode to joy", _))));
        assert!(matches!(playable("beep", has), Some(Playable::Beep)));
        assert!(playable("fanfaronade", has).is_none());
        assert!(TUNES.iter().all(|(_, notes)| crate::sound::parse(notes).is_ok()));
    }

    fn test_kai_names_programs() {
        assert_eq!(program_word("the Erlang shell"), "erl");
        assert_eq!(program_word("lua repl"), "lua");
        assert_eq!(program_word("the task manager"), "task manager");
        assert_eq!(program_name("/bin/lua.elf.b64"), "lua");
        assert_eq!(program_name("iex"), "iex");
    }

    pub fn run() {
        crate::test::run_all(&[
            &test_kai_names_settings,
            &test_kai_reads_setting_values,
            &test_kai_finds_sounds,
            &test_kai_names_programs,
        ]);
    }
}
