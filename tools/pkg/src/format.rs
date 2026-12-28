//! The text formats KOS's packages use, shared with /bin/pkg on KOS
//! (userspace/cmd/pkg): every one is lines of `key value`.
//!
//! - A package's `.PKGINFO` (its first tar member): `name`, `version`,
//!   `description`, `depends` (space-separated names), `required` (`yes`:
//!   every system has it, so `upgrade` installs it if it's missing) and a
//!   `conffile` line per configuration file (paths from `/`).
//! - The repository's `index`: `kos-repo 1`, then a stanza per package,
//!   each a blank line then its `.PKGINFO`'s keys (bar `conffile`) plus
//!   `sha256` (of the .kpkg), `size` and `file` (its name in the repository).
//!   `index.sig` is the Ed25519 signature of `index`, in hex.
//! - What's installed, `/.kos/pkg/installed/<name>`: its `.PKGINFO` lines,
//!   `sha256` of the .kpkg it came from, then `dir <path>` and
//!   `file <sha256> <path>` for what it put on the disk.

use std::fmt::Write;

#[derive(Clone, Debug, Default, PartialEq)]
pub struct Info {
    pub name: String,
    pub version: String,
    pub description: String,
    pub depends: Vec<String>,
    pub required: bool,
    pub conffiles: Vec<String>,
}

impl Info {
    pub fn to_text(&self) -> String {
        let mut s = String::new();
        writeln!(s, "name {}", self.name).unwrap();
        writeln!(s, "version {}", self.version).unwrap();
        if !self.description.is_empty() {
            writeln!(s, "description {}", self.description).unwrap();
        }
        if !self.depends.is_empty() {
            writeln!(s, "depends {}", self.depends.join(" ")).unwrap();
        }
        if self.required {
            writeln!(s, "required yes").unwrap();
        }
        for c in &self.conffiles {
            writeln!(s, "conffile {c}").unwrap();
        }
        s
    }

    /// Takes the key/value line if it's one of Info's.
    fn take(&mut self, key: &str, value: &str) -> bool {
        match key {
            "name" => self.name = value.into(),
            "version" => self.version = value.into(),
            "description" => self.description = value.into(),
            "depends" => self.depends = value.split_whitespace().map(String::from).collect(),
            "required" => self.required = value == "yes",
            "conffile" => self.conffiles.push(value.into()),
            _ => return false,
        }
        true
    }

    pub fn parse(text: &str) -> Info {
        let mut info = Info::default();
        for (k, v) in lines(text) {
            info.take(k, v);
        }
        info
    }
}

/// `key value` pairs, skipping blank lines and `#` comments.
pub fn lines(text: &str) -> impl Iterator<Item = (&str, &str)> {
    text.lines().filter_map(|l| {
        let l = l.trim_end();
        if l.is_empty() || l.starts_with('#') {
            return None;
        }
        Some(l.split_once(' ').unwrap_or((l, "")))
    })
}

/// One package in a repository's index.
#[derive(Clone, Debug)]
pub struct Entry {
    pub info: Info,
    pub sha256: String,
    pub size: u64,
    pub file: String,
}

pub fn index_text(entries: &[Entry]) -> String {
    let mut s = String::from("kos-repo 1\n");
    for e in entries {
        let mut info = e.info.clone();
        info.conffiles.clear();
        s.push('\n');
        s.push_str(&info.to_text());
        writeln!(s, "sha256 {}", e.sha256).unwrap();
        writeln!(s, "size {}", e.size).unwrap();
        writeln!(s, "file {}", e.file).unwrap();
    }
    s
}

pub fn parse_index(text: &str) -> Result<Vec<Entry>, String> {
    let mut out = Vec::new();
    let mut stanzas = text.split("\n\n");
    if stanzas.next().map(str::trim) != Some("kos-repo 1") {
        return Err("not a KOS package index (kos-repo 1)".into());
    }
    for stanza in stanzas {
        if stanza.trim().is_empty() {
            continue;
        }
        let mut e = Entry { info: Info::default(), sha256: String::new(), size: 0, file: String::new() };
        for (k, v) in lines(stanza) {
            if e.info.take(k, v) {
                continue;
            }
            match k {
                "sha256" => e.sha256 = v.into(),
                "size" => e.size = v.parse().unwrap_or(0),
                "file" => e.file = v.into(),
                _ => {}
            }
        }
        out.push(e);
    }
    Ok(out)
}

/// An installed package's record.
#[derive(Clone, Debug, Default)]
pub struct Installed {
    pub info: Info,
    pub sha256: String,
    pub dirs: Vec<String>,
    /// (sha256 of its contents as installed, absolute path)
    pub files: Vec<(String, String)>,
}

impl Installed {
    pub fn to_text(&self) -> String {
        let mut s = self.info.to_text();
        writeln!(s, "sha256 {}", self.sha256).unwrap();
        for d in &self.dirs {
            writeln!(s, "dir {d}").unwrap();
        }
        for (h, f) in &self.files {
            writeln!(s, "file {h} {f}").unwrap();
        }
        s
    }

    pub fn parse(text: &str) -> Installed {
        let mut r = Installed::default();
        for (k, v) in lines(text) {
            if r.info.take(k, v) {
                continue;
            }
            match k {
                "sha256" => r.sha256 = v.into(),
                "dir" => r.dirs.push(v.into()),
                "file" => {
                    if let Some((h, p)) = v.split_once(' ') {
                        r.files.push((h.into(), p.into()));
                    }
                }
                _ => {}
            }
        }
        r
    }
}

pub fn hex(bytes: &[u8]) -> String {
    bytes.iter().map(|b| format!("{b:02x}")).collect()
}

pub fn unhex(s: &str) -> Option<Vec<u8>> {
    let s = s.trim();
    if s.len() % 2 != 0 {
        return None;
    }
    (0..s.len()).step_by(2).map(|i| u8::from_str_radix(&s[i..i + 2], 16).ok()).collect()
}

pub fn sha256(data: &[u8]) -> String {
    use sha2::Digest;
    hex(&sha2::Sha256::digest(data))
}
