//! KOS's packages, from this computer.
//!
//!     kos-pkg keygen <key>                 make a signing key (if there isn't one)
//!     kos-pkg pubkey <key>                 print its public key, in hex
//!     kos-pkg build --spec <spec> --key <key> --out <repo> <dir>...
//!     kos-pkg install --image <img> --repo <repo> (--all | <name>...)
//!     kos-pkg upgrade --image <img> --repo <repo>
//!     kos-pkg list --image <img>
//!
//! `build` splits the files in the `dir`s (laid out as on the disk, later
//! ones winning, as kos-mkdisk takes them) into packages as `spec` says,
//! writes each as <repo>/<name>.kpkg, and the signed index. A package's
//! version is the spec's, then `+` and the start of a hash of its contents,
//! so it changes exactly when they do.
//!
//! `install` and `upgrade` work on a disk image directly, as /bin/pkg does
//! on a running KOS (userspace/cmd/pkg): `make disk` installs every
//! package into a fresh image, and `make update` upgrades the one you have
//! without touching anything else on it. Upgrading reinstalls each
//! package whose .kpkg changed, installs `required` ones the image hasn't
//! got, and removes what a new version no longer has. A configuration file
//! (`conffile`) that was changed on the disk is kept, with the package's
//! version next to it as <name>.new.

mod format;
mod image;
mod kpkg;
mod spec;

use std::collections::{BTreeMap, BTreeSet};
use std::fs;
use std::path::{Path, PathBuf};
use std::process::exit;

use ed25519_dalek::{Signer, SigningKey, Verifier, VerifyingKey};
use format::{Entry, Info, Installed, hex, sha256, unhex};
use image::Image;
use kpkg::Member;

const DB: &str = "/.kos/pkg/installed";

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let result = match args.first().map(String::as_str) {
        Some("keygen") if args.len() == 2 => keygen(&args[1]),
        Some("pubkey") if args.len() == 2 => load_key(&args[1]).map(|k| println!("{}", hex(k.verifying_key().as_bytes()))),
        Some("build") => build(&args[1..]),
        Some("install") => image_command(&args[1..], false),
        Some("upgrade") => image_command(&args[1..], true),
        Some("list") => list(&args[1..]),
        _ => Err("usage: kos-pkg keygen|pubkey|build|install|upgrade|list (see tools/pkg/src/main.rs)".into()),
    };
    if let Err(e) = result {
        eprintln!("kos-pkg: {e}");
        exit(1);
    }
}

/// `--name value` options and the rest.
fn options(args: &[String], names: &[&str]) -> Result<(BTreeMap<String, String>, Vec<String>), String> {
    let mut opts = BTreeMap::new();
    let mut rest = Vec::new();
    let mut i = 0;
    while i < args.len() {
        let a = &args[i];
        if let Some(name) = a.strip_prefix("--") {
            if name == "all" {
                opts.insert("all".into(), String::new());
            } else if names.contains(&name) {
                let v = args.get(i + 1).ok_or(format!("--{name} needs a value"))?;
                opts.insert(name.into(), v.clone());
                i += 1;
            } else {
                return Err(format!("unknown option --{name}"));
            }
        } else {
            rest.push(a.clone());
        }
        i += 1;
    }
    Ok((opts, rest))
}

fn need<'a>(opts: &'a BTreeMap<String, String>, name: &str) -> Result<&'a str, String> {
    opts.get(name).map(String::as_str).ok_or(format!("--{name} is needed"))
}

// ---- keys -------------------------------------------------------------------------------

fn keygen(path: &str) -> Result<(), String> {
    if Path::new(path).exists() {
        return Ok(());
    }
    let mut seed = [0u8; 32];
    fs::File::open("/dev/urandom").and_then(|mut f| std::io::Read::read_exact(&mut f, &mut seed)).map_err(|e| e.to_string())?;
    if let Some(dir) = Path::new(path).parent() {
        fs::create_dir_all(dir).map_err(|e| e.to_string())?;
    }
    fs::write(path, hex(&seed) + "\n").map_err(|e| format!("{path}: {e}"))?;
    #[cfg(unix)]
    {
        use std::os::unix::fs::PermissionsExt;
        fs::set_permissions(path, fs::Permissions::from_mode(0o600)).map_err(|e| e.to_string())?;
    }
    eprintln!("kos-pkg: made a package signing key, {path}; keep it: KOS disks built with it trust only packages it signed");
    Ok(())
}

fn load_key(path: &str) -> Result<SigningKey, String> {
    let text = fs::read_to_string(path).map_err(|e| format!("{path}: {e} (make one with kos-pkg keygen)"))?;
    let seed: [u8; 32] = unhex(&text).and_then(|v| v.try_into().ok()).ok_or(format!("{path}: not a key"))?;
    Ok(SigningKey::from_bytes(&seed))
}

// ---- build ------------------------------------------------------------------------------

/// Every file and folder under `root`, relative, '/'-separated.
fn walk(root: &Path, rel: &str, files: &mut BTreeMap<String, PathBuf>, dirs: &mut BTreeSet<String>) -> Result<(), String> {
    let dir = if rel.is_empty() { root.to_path_buf() } else { root.join(rel) };
    for entry in fs::read_dir(&dir).map_err(|e| format!("{}: {e}", dir.display()))? {
        let entry = entry.map_err(|e| e.to_string())?;
        let name = entry.file_name().to_string_lossy().into_owned();
        if name == ".DS_Store" || name.starts_with("._") {
            continue;
        }
        let path = if rel.is_empty() { name } else { format!("{rel}/{name}") };
        if entry.file_type().map_err(|e| e.to_string())?.is_dir() {
            dirs.insert(path.clone());
            walk(root, &path, files, dirs)?;
        } else {
            files.insert(path, entry.path());
        }
    }
    Ok(())
}

fn build(args: &[String]) -> Result<(), String> {
    let (opts, dirs) = options(args, &["spec", "key", "out"])?;
    let specs = spec::parse(&fs::read_to_string(need(&opts, "spec")?).map_err(|e| e.to_string())?)?;
    let key = load_key(need(&opts, "key")?)?;
    let out = PathBuf::from(need(&opts, "out")?);
    // Later folders win, as with kos-mkdisk. Matched case-insensitively,
    // since FAT ignores case.
    let mut files = BTreeMap::new();
    let mut folders = BTreeSet::new();
    for d in &dirs {
        let mut f = BTreeMap::new();
        walk(Path::new(d), "", &mut f, &mut folders)?;
        for (rel, src) in f {
            files.retain(|k: &String, _| !k.eq_ignore_ascii_case(&rel));
            files.insert(rel, src);
        }
    }
    let mut owned: BTreeMap<String, Vec<String>> = BTreeMap::new();
    let mut unowned = Vec::new();
    for rel in files.keys() {
        match specs.iter().find(|s| s.patterns.iter().any(|p| spec::matches(p, rel))) {
            Some(s) => owned.entry(s.name.clone()).or_default().push(rel.clone()),
            None => unowned.push(rel.clone()),
        }
    }
    if !unowned.is_empty() {
        return Err(format!("no package in the spec has these files:\n  {}", unowned.join("\n  ")));
    }
    fs::create_dir_all(&out).map_err(|e| e.to_string())?;
    let mut entries = Vec::new();
    for s in &specs {
        let Some(paths) = owned.get(&s.name) else { continue };
        // Its folders: every parent of its files.
        let mut dirs = BTreeSet::new();
        for p in paths {
            let mut at = p.as_str();
            while let Some((parent, _)) = at.rsplit_once('/') {
                dirs.insert(parent.to_string());
                at = parent;
            }
        }
        let mut members: Vec<Member> = dirs.iter().map(|d| Member::Dir(d.clone())).collect();
        let mut content_hash = Vec::new();
        for p in paths {
            let data = fs::read(&files[p]).map_err(|e| format!("{}: {e}", files[p].display()))?;
            content_hash.extend_from_slice(p.as_bytes());
            content_hash.push(0);
            content_hash.extend_from_slice(sha256(&data).as_bytes());
            members.push(Member::File(p.clone(), data));
        }
        let mut info = Info {
            name: s.name.clone(),
            version: String::new(),
            description: s.description.clone(),
            depends: s.depends.clone(),
            required: s.required,
            conffiles: s.conffiles.clone(),
        };
        content_hash.extend_from_slice(info.to_text().as_bytes());
        info.version = format!("{}+{}", s.version, &sha256(&content_hash)[..8]);
        let bytes = kpkg::write(&info, &members)?;
        let file = format!("{}.kpkg", s.name);
        fs::write(out.join(&file), &bytes).map_err(|e| e.to_string())?;
        entries.push(Entry { info, sha256: sha256(&bytes), size: bytes.len() as u64, file });
    }
    // A package needing one that wasn't built (no files) is left out too.
    loop {
        let missing = entries.iter().position(|e| e.info.depends.iter().any(|d| !entries.iter().any(|x| &x.info.name == d)));
        let Some(i) = missing else { break };
        let e = entries.remove(i);
        eprintln!("kos-pkg: leaving out {}: it needs {}, which wasn't built", e.info.name, e.info.depends.join(" "));
        let _ = fs::remove_file(out.join(&e.file));
    }
    // Packages from an earlier build that this one hasn't got.
    for f in fs::read_dir(&out).map_err(|e| e.to_string())? {
        let f = f.map_err(|e| e.to_string())?;
        let name = f.file_name().to_string_lossy().into_owned();
        if name.ends_with(".kpkg") && !entries.iter().any(|e| e.file == name) {
            let _ = fs::remove_file(f.path());
        }
    }
    let index = format::index_text(&entries);
    let sig = key.sign(index.as_bytes());
    fs::write(out.join("index"), &index).map_err(|e| e.to_string())?;
    fs::write(out.join("index.sig"), hex(&sig.to_bytes()) + "\n").map_err(|e| e.to_string())?;
    let total: u64 = entries.iter().map(|e| e.size).sum();
    println!("kos-pkg: {} packages, {:.1} MB, in {}", entries.len(), total as f64 / 1e6, out.display());
    Ok(())
}

// ---- the repository ---------------------------------------------------------------------

struct Repo {
    dir: PathBuf,
    entries: Vec<Entry>,
}

impl Repo {
    fn open(dir: &str, key: Option<&str>) -> Result<Repo, String> {
        let dir = PathBuf::from(dir);
        let index = fs::read_to_string(dir.join("index")).map_err(|e| format!("{}/index: {e}", dir.display()))?;
        if let Some(key) = key {
            let pk: VerifyingKey = load_key(key)?.verifying_key();
            let sig = fs::read_to_string(dir.join("index.sig")).ok().and_then(|s| unhex(&s)).and_then(|v| <[u8; 64]>::try_from(v).ok());
            let sig = sig.ok_or("the index has no signature")?;
            pk.verify(index.as_bytes(), &ed25519_dalek::Signature::from_bytes(&sig)).map_err(|_| "the index's signature is wrong")?;
        }
        Ok(Repo { entries: format::parse_index(&index)?, dir })
    }

    fn get(&self, name: &str) -> Option<&Entry> {
        self.entries.iter().find(|e| e.info.name == name)
    }

    fn fetch(&self, e: &Entry) -> Result<Vec<u8>, String> {
        let bytes = fs::read(self.dir.join(&e.file)).map_err(|err| format!("{}: {err}", e.file))?;
        if sha256(&bytes) != e.sha256 {
            return Err(format!("{}: its sha256 doesn't match the index", e.file));
        }
        Ok(bytes)
    }
}

// ---- installing into an image ------------------------------------------------------------

fn installed(img: &Image) -> BTreeMap<String, Installed> {
    let mut out = BTreeMap::new();
    for name in img.list(DB) {
        if let Some(text) = img.read(&format!("{DB}/{name}")).and_then(|d| String::from_utf8(d).ok()) {
            let r = Installed::parse(&text);
            if !r.info.name.is_empty() {
                out.insert(r.info.name.clone(), r);
            }
        }
    }
    out
}

/// `names` and everything they need, dependencies first.
fn closure(repo: &Repo, names: &[String]) -> Result<Vec<String>, String> {
    fn visit(repo: &Repo, name: &str, out: &mut Vec<String>, stack: &mut Vec<String>) -> Result<(), String> {
        if out.iter().any(|n| n == name) {
            return Ok(());
        }
        if stack.iter().any(|n| n == name) {
            return Err(format!("dependency loop: {} -> {name}", stack.join(" -> ")));
        }
        let e = repo.get(name).ok_or(format!("no package {name} in the repository"))?;
        stack.push(name.into());
        for d in &e.info.depends {
            visit(repo, d, out, stack)?;
        }
        stack.pop();
        out.push(name.into());
        Ok(())
    }
    let mut out = Vec::new();
    for n in names {
        visit(repo, n, &mut out, &mut Vec::new())?;
    }
    Ok(out)
}

fn lower(s: &str) -> String {
    s.to_ascii_lowercase()
}

/// Installs (or upgrades to) one package from its .kpkg bytes.
fn install_one(img: &Image, db: &mut BTreeMap<String, Installed>, sha: &str, bytes: &[u8]) -> Result<(), String> {
    let (info, members) = kpkg::read(bytes)?;
    let old = db.get(&info.name).cloned();
    let conf: BTreeSet<String> = info.conffiles.iter().map(|c| lower(c)).collect();
    // Who has each path now (other packages only).
    let mut owner: BTreeMap<String, String> = BTreeMap::new();
    for (n, r) in db.iter() {
        if *n != info.name {
            for (_, p) in &r.files {
                owner.insert(lower(p), n.clone());
            }
        }
    }
    let mut record = Installed { info: info.clone(), sha256: sha.into(), dirs: Vec::new(), files: Vec::new() };
    for m in &members {
        match m {
            Member::Dir(p) => {
                let path = format!("/{p}");
                img.mkdirs(&path)?;
                record.dirs.push(path);
            }
            Member::File(p, data) => {
                let path = format!("/{p}");
                if let Some(other) = owner.get(&lower(&path)) {
                    // Moved between packages: the new owner takes it.
                    eprintln!("kos-pkg: {path} moves from {other} to {}", info.name);
                    if let Some(r) = db.get_mut(other) {
                        r.files.retain(|(_, f)| lower(f) != lower(&path));
                    }
                }
                let new_hash = sha256(data);
                if conf.contains(&lower(&path)) {
                    if let Some(now) = img.read(&path) {
                        let now_hash = sha256(&now);
                        let was = old.as_ref().and_then(|o| o.files.iter().find(|(_, f)| lower(f) == lower(&path)).map(|(h, _)| h.clone()));
                        if now_hash != new_hash && Some(&now_hash) != was.as_ref() {
                            img.write(&format!("{path}.new"), data)?;
                            println!("  kept your {path}; the package's is {path}.new");
                            record.files.push((new_hash, path));
                            continue;
                        }
                    }
                }
                img.write(&path, data)?;
                record.files.push((new_hash, path));
            }
        }
    }
    // What the old version had and this one hasn't.
    if let Some(old) = &old {
        let now: BTreeSet<String> = record.files.iter().map(|(_, f)| lower(f)).collect();
        for (h, f) in &old.files {
            if now.contains(&lower(f)) || owner.contains_key(&lower(f)) {
                continue;
            }
            if conf.contains(&lower(f)) && img.read(f).map(|d| sha256(&d)) != Some(h.clone()) {
                continue;
            }
            img.remove(f);
        }
        let dirs: BTreeSet<String> = record.dirs.iter().map(|d| lower(d)).collect();
        let mut gone: Vec<&String> = old.dirs.iter().filter(|d| !dirs.contains(&lower(d))).collect();
        gone.sort_by_key(|d| std::cmp::Reverse(d.len()));
        for d in gone {
            img.remove(d);
        }
    }
    img.write(&format!("{DB}/{}", info.name), record.to_text().as_bytes())?;
    db.insert(info.name.clone(), record);
    Ok(())
}

fn image_command(args: &[String], upgrade: bool) -> Result<(), String> {
    let (opts, names) = options(args, &["image", "repo", "key"])?;
    let repo = Repo::open(need(&opts, "repo")?, opts.get("key").map(String::as_str))?;
    let img = Image::open(need(&opts, "image")?)?;
    let mut db = installed(&img);
    let wanted: Vec<String> = if upgrade && db.is_empty() {
        // A disk from before packages: every package it has files of
        // (the files are replaced, and from then on belong to it).
        let mut w = Vec::new();
        for e in &repo.entries {
            let (_, members) = kpkg::read(&repo.fetch(e)?)?;
            let present = members.iter().any(|m| matches!(m, Member::File(p, _) if img.exists(&format!("/{p}"))));
            if present || e.info.required {
                w.push(e.info.name.clone());
            }
        }
        println!("  no packages recorded on this disk: adopting the {} it has files of", w.len());
        w
    } else if upgrade {
        let mut w: Vec<String> = db.keys().filter(|n| repo.get(n).is_some()).cloned().collect();
        for e in &repo.entries {
            if e.info.required && !w.contains(&e.info.name) {
                w.push(e.info.name.clone());
            }
        }
        for n in db.keys() {
            if repo.get(n).is_none() {
                println!("  {n} isn't in the repository any more; left as it is");
            }
        }
        w
    } else if opts.contains_key("all") {
        repo.entries.iter().map(|e| e.info.name.clone()).collect()
    } else if names.is_empty() {
        return Err("install what? (--all, or package names)".into());
    } else {
        names
    };
    let order = closure(&repo, &wanted)?;
    let mut changed = 0;
    for name in &order {
        let e = repo.get(name).unwrap();
        let was = db.get(name).map(|r| (r.sha256.clone(), r.info.version.clone()));
        if was.as_ref().map(|(s, _)| s) == Some(&e.sha256) {
            continue;
        }
        let bytes = repo.fetch(e)?;
        match &was {
            Some((_, v)) => println!("upgrading {name} {v} -> {}", e.info.version),
            None => println!("installing {name} {}", e.info.version),
        }
        install_one(&img, &mut db, &e.sha256, &bytes)?;
        changed += 1;
    }
    // Owners lost files to other packages: their records are rewritten.
    for (n, r) in &db {
        if !order.contains(n) {
            img.write(&format!("{DB}/{n}"), r.to_text().as_bytes())?;
        }
    }
    img.close()?;
    println!("kos-pkg: {changed} package{} {}", if changed == 1 { "" } else { "s" }, if upgrade { "upgraded or added" } else { "installed" });
    Ok(())
}

fn list(args: &[String]) -> Result<(), String> {
    let (opts, _) = options(args, &["image"])?;
    let img = Image::open(need(&opts, "image")?)?;
    for (n, r) in installed(&img) {
        println!("{n:<20} {:<24} {}", r.info.version, r.info.description);
    }
    Ok(())
}
