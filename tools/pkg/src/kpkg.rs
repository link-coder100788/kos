//! .kpkg files: a gzip'd POSIX (ustar) tar whose first member is
//! `.PKGINFO` (see format.rs), then the package's folders and files, with
//! paths relative to `/`. Written the same way every time (sorted, mtime 0,
//! owner 0), so the same contents always make the same bytes, and a
//! package's sha256 says what's in it.

use std::io::{Read, Write};

use crate::format::Info;

pub enum Member {
    Dir(String),
    File(String, Vec<u8>),
}

fn octal(field: &mut [u8], value: u64) {
    let s = format!("{:0width$o}", value, width = field.len() - 1);
    field[..s.len()].copy_from_slice(s.as_bytes());
    field[field.len() - 1] = 0;
}

fn header(path: &str, size: u64, dir: bool) -> Result<[u8; 512], String> {
    let mut h = [0u8; 512];
    let (prefix, name) = if path.len() <= 100 {
        ("", path)
    } else {
        // ustar: up to 155 bytes of folders in `prefix`, the rest in `name`.
        let mut split = None;
        for (i, c) in path.char_indices() {
            if c == '/' && i <= 155 && path.len() - i - 1 <= 100 {
                split = Some(i);
                break;
            }
        }
        let i = split.ok_or_else(|| format!("{path}: too long for a tar header"))?;
        (&path[..i], &path[i + 1..])
    };
    h[..name.len()].copy_from_slice(name.as_bytes());
    octal(&mut h[100..108], if dir { 0o755 } else { 0o644 });
    octal(&mut h[108..116], 0);
    octal(&mut h[116..124], 0);
    octal(&mut h[124..136], size);
    octal(&mut h[136..148], 0);
    h[156] = if dir { b'5' } else { b'0' };
    h[257..263].copy_from_slice(b"ustar\0");
    h[263..265].copy_from_slice(b"00");
    h[345..345 + prefix.len()].copy_from_slice(prefix.as_bytes());
    h[148..156].fill(b' ');
    let sum: u32 = h.iter().map(|&b| b as u32).sum();
    let s = format!("{:06o}\0 ", sum);
    h[148..156].copy_from_slice(s.as_bytes());
    Ok(h)
}

/// The .kpkg bytes for `info` and `members` (in the order given).
pub fn write(info: &Info, members: &[Member]) -> Result<Vec<u8>, String> {
    let mut tar = Vec::new();
    let mut add = |path: &str, data: Option<&[u8]>| -> Result<(), String> {
        let h = header(path, data.map_or(0, |d| d.len() as u64), data.is_none())?;
        tar.extend_from_slice(&h);
        if let Some(d) = data {
            tar.extend_from_slice(d);
            tar.resize(tar.len().next_multiple_of(512), 0);
        }
        Ok(())
    };
    add(".PKGINFO", Some(info.to_text().as_bytes()))?;
    for m in members {
        match m {
            Member::Dir(p) => add(&format!("{p}/"), None)?,
            Member::File(p, d) => add(p, Some(d))?,
        }
    }
    tar.extend_from_slice(&[0u8; 1024]);
    let mut gz = flate2::GzBuilder::new().mtime(0).write(Vec::new(), flate2::Compression::best());
    gz.write_all(&tar).map_err(|e| e.to_string())?;
    gz.finish().map_err(|e| e.to_string())
}

fn parse_octal(field: &[u8]) -> u64 {
    let mut v = 0;
    for &b in field.iter().skip_while(|&&b| b == b' ') {
        if !(b'0'..=b'7').contains(&b) {
            break;
        }
        v = v * 8 + (b - b'0') as u64;
    }
    v
}

fn cstr(field: &[u8]) -> &str {
    let end = field.iter().position(|&b| b == 0).unwrap_or(field.len());
    std::str::from_utf8(&field[..end]).unwrap_or("")
}

/// Reads a .kpkg: its info and members.
pub fn read(kpkg: &[u8]) -> Result<(Info, Vec<Member>), String> {
    let mut tar = Vec::new();
    flate2::read::GzDecoder::new(kpkg).read_to_end(&mut tar).map_err(|e| format!("not a gzip file: {e}"))?;
    let mut at = 0;
    let mut info = None;
    let mut members = Vec::new();
    while at + 512 <= tar.len() {
        let h = &tar[at..at + 512];
        if h.iter().all(|&b| b == 0) {
            break;
        }
        let name = cstr(&h[0..100]);
        let prefix = cstr(&h[345..500]);
        let path = if prefix.is_empty() { name.to_string() } else { format!("{prefix}/{name}") };
        let size = parse_octal(&h[124..136]) as usize;
        let kind = h[156];
        at += 512;
        if at + size > tar.len() {
            return Err(format!("{path}: truncated"));
        }
        let data = &tar[at..at + size];
        at += size.next_multiple_of(512);
        let path = path.trim_end_matches('/').to_string();
        if path.split('/').any(|p| p == ".." || p.is_empty()) || path.starts_with('/') {
            return Err(format!("{path}: a path outside the disk"));
        }
        if path == ".PKGINFO" {
            info = Some(Info::parse(std::str::from_utf8(data).map_err(|_| ".PKGINFO isn't text")?));
        } else if kind == b'5' {
            members.push(Member::Dir(path));
        } else if kind == b'0' || kind == 0 {
            members.push(Member::File(path, data.to_vec()));
        } else {
            return Err(format!("{path}: only files and folders can be in a package"));
        }
    }
    Ok((info.ok_or("no .PKGINFO")?, members))
}
