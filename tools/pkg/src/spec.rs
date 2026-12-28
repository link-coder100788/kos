//! tools/pkg/packages.spec: which of the files `make` lays out go in which
//! package. Stanzas separated by blank lines:
//!
//! ```text
//! package lua
//! version 5.4.7
//! description Lua, the scripting language
//! depends libc
//! required yes
//! files bin/lua.elf.b64
//! conffiles .kos/pkg/sources
//! ```
//!
//! `files` (which may repeat) are patterns relative to `/`: `*` and `?`
//! within one path segment, `**` for any number of segments. Each file
//! goes in the first package with a pattern that matches it, and every
//! file must go somewhere. A package with no files (its part wasn't built)
//! is left out.

use crate::format::lines;

#[derive(Debug, Default)]
pub struct Spec {
    pub name: String,
    pub version: String,
    pub description: String,
    pub depends: Vec<String>,
    pub required: bool,
    pub patterns: Vec<String>,
    pub conffiles: Vec<String>,
}

pub fn parse(text: &str) -> Result<Vec<Spec>, String> {
    let mut out: Vec<Spec> = Vec::new();
    for stanza in text.split("\n\n") {
        let mut s = Spec::default();
        for (k, v) in lines(stanza) {
            match k {
                "package" => s.name = v.into(),
                "version" => s.version = v.into(),
                "description" => s.description = v.into(),
                "depends" => s.depends = v.split_whitespace().map(String::from).collect(),
                "required" => s.required = v == "yes",
                "files" => s.patterns.extend(v.split_whitespace().map(String::from)),
                "conffiles" => s.conffiles.extend(v.split_whitespace().map(|c| format!("/{}", c.trim_start_matches('/')))),
                _ => return Err(format!("packages.spec: unknown key {k}")),
            }
        }
        if s.name.is_empty() {
            if s.patterns.is_empty() {
                continue;
            }
            return Err("packages.spec: a stanza without `package`".into());
        }
        if s.version.is_empty() {
            return Err(format!("packages.spec: {} has no version", s.name));
        }
        out.push(s);
    }
    Ok(out)
}

fn segment_matches(p: &[u8], s: &[u8]) -> bool {
    match (p.first(), s.first()) {
        (None, None) => true,
        (Some(b'*'), _) => segment_matches(&p[1..], s) || (!s.is_empty() && segment_matches(p, &s[1..])),
        (Some(b'?'), Some(_)) => segment_matches(&p[1..], &s[1..]),
        (Some(a), Some(b)) if a == b => segment_matches(&p[1..], &s[1..]),
        _ => false,
    }
}

fn parts_match(p: &[&str], s: &[&str]) -> bool {
    match p.first() {
        None => s.is_empty(),
        Some(&"**") => (0..=s.len()).any(|i| parts_match(&p[1..], &s[i..])),
        Some(seg) => !s.is_empty() && segment_matches(seg.as_bytes(), s[0].as_bytes()) && parts_match(&p[1..], &s[1..]),
    }
}

/// Does `pattern` match `path` (both relative, `/`-separated)?
pub fn matches(pattern: &str, path: &str) -> bool {
    let p: Vec<&str> = pattern.trim_matches('/').split('/').collect();
    let s: Vec<&str> = path.split('/').collect();
    parts_match(&p, &s)
}

#[cfg(test)]
mod tests {
    use super::matches;

    #[test]
    fn globs() {
        assert!(matches("bin/*.elf.b64", "bin/ls.elf.b64"));
        assert!(!matches("bin/*.elf.b64", "bin/sub/ls.elf.b64"));
        assert!(matches("otp/**", "otp/lib/a/b.beam"));
        assert!(matches(".kos/include/**", ".kos/include/sys/stat.h"));
        assert!(matches("bin/?s.elf.b64", "bin/ls.elf.b64"));
        assert!(!matches("bin/ls.elf.b64", "bin/lsx.elf.b64"));
    }
}
