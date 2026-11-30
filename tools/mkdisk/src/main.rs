//! Builds a FAT disk image for KOS from host directories.
//!
//!     kos-mkdisk <image> <size-MiB> <dir>...
//!     kos-mkdisk --put <image> <dir> <dest>
//!     kos-mkdisk --sdcard <card-image> <boot-dir> <kos-disk-image>
//!
//! The first form creates (or overwrites) `image`, formats it with the same
//! `fatfs` crate the kernel mounts it with, then copies the contents of each
//! `dir` into the root of the volume. Later directories win on name clashes.
//!
//! `--put` copies `dir`'s contents into folder `dest` of an existing image,
//! replacing files with the same names and leaving everything else alone,
//! so files written from inside KOS survive.
//!
//! `--sdcard` builds a whole SD card for a Raspberry Pi 5: an MBR, a FAT
//! boot partition with `boot-dir`'s files for the firmware, and KOS's own
//! disk image as a second partition of type 0xDA, which is what the
//! kernel looks for (filesys/fs_task.rs).

use std::fs::{self, OpenOptions};
use std::io::{self, Write};
use std::path::Path;
use std::process::exit;

use fatfs::{DefaultTimeProvider, FileSystem, FormatVolumeOptions, FsOptions, LossyOemCpConverter, StdIoWrapper};

type Dir<'a> = fatfs::Dir<'a, StdIoWrapper<fs::File>, DefaultTimeProvider, LossyOemCpConverter>;

fn copy_tree(host: &Path, dir: &Dir, depth: usize) -> io::Result<()> {
    let mut entries: Vec<_> = fs::read_dir(host)?.collect::<Result<_, _>>()?;
    entries.sort_by_key(|e| e.file_name());
    for entry in entries {
        let name = entry.file_name();
        let name = name.to_str().expect("non-UTF-8 file name");
        if name == ".DS_Store" || name.starts_with("._") {
            continue;
        }
        let indent = "  ".repeat(depth + 1);
        if entry.file_type()?.is_dir() {
            println!("{indent}{name}/");
            let sub = dir.create_dir(name).map_err(fat_err)?;
            copy_tree(&entry.path(), &sub, depth + 1)?;
        } else {
            let data = fs::read(entry.path())?;
            println!("{indent}{name} ({} bytes)", data.len());
            let mut file = dir.create_file(name).map_err(fat_err)?;
            file.truncate().map_err(fat_err)?;
            file.write_all(&data)?;
        }
    }
    Ok(())
}

fn fat_err<E: std::fmt::Debug>(e: fatfs::Error<E>) -> io::Error {
    io::Error::other(format!("{e:?}"))
}

/// `--put`: copy `dir` into `dest` (created if needed) in an existing image.
fn put(image: &str, dir: &str, dest: &str) -> io::Result<()> {
    let file = OpenOptions::new().read(true).write(true).open(image)?;
    let fs = FileSystem::new(StdIoWrapper::new(file), FsOptions::new()).map_err(fat_err)?;
    {
        let mut target = fs.root_dir();
        for part in dest.split('/').filter(|p| !p.is_empty()) {
            // Opens the folder if it's already there.
            target = target.create_dir(part).map_err(fat_err)?;
        }
        println!("{image}: into /{}:", dest.trim_matches('/'));
        copy_tree(Path::new(dir), &target, 0)?;
    }
    fs.unmount().map_err(fat_err)?;
    Ok(())
}

/// Where partitions start and the boot partition's size, in sectors.
const SECTOR: u64 = 512;
const FIRST_LBA: u64 = 2048;
const BOOT_SECTORS: u64 = 64 * 1024 * 1024 / SECTOR;
/// The partition type KOS mounts: 0xDA, "non-FS data", so other systems
/// leave it alone.
const KOS_PART_TYPE: u8 = 0xDA;

/// `--sdcard`: an MBR, a boot partition holding `boot_dir`, and `disk`.
fn sdcard(out: &str, boot_dir: &str, disk: &str) -> io::Result<()> {
    // The boot partition is built in a file of its own first.
    let boot_path = format!("{out}.boot");
    let file = OpenOptions::new().read(true).write(true).create(true).truncate(true).open(&boot_path)?;
    file.set_len(BOOT_SECTORS * SECTOR)?;
    let mut boot = StdIoWrapper::new(file);
    fatfs::format_volume(&mut boot, FormatVolumeOptions::new().volume_label(*b"BOOT       ")).map_err(fat_err)?;
    let fs = FileSystem::new(boot, FsOptions::new()).map_err(fat_err)?;
    let boot_type = match fs.fat_type() {
        fatfs::FatType::Fat32 => 0x0C,
        _ => 0x0E,  // FAT12/16, LBA
    };
    println!("{out}: boot partition ({:?}):", fs.fat_type());
    copy_tree(Path::new(boot_dir), &fs.root_dir(), 0)?;
    fs.unmount().map_err(fat_err)?;
    let boot = fs::read(&boot_path)?;
    fs::remove_file(&boot_path)?;

    let kos = fs::read(disk)?;
    assert!(kos.len() as u64 % SECTOR == 0, "{disk} isn't whole sectors");
    let kos_lba = FIRST_LBA + BOOT_SECTORS;
    let kos_sectors = kos.len() as u64 / SECTOR;

    let mut mbr = [0u8; 512];
    mbr[440..444].copy_from_slice(&0x4b4f_5321u32.to_le_bytes());  // disk signature
    let entry = |mbr: &mut [u8; 512], i: usize, kind: u8, lba: u64, sectors: u64| {
        let e = &mut mbr[446 + i * 16..446 + (i + 1) * 16];
        // Not bootable; CHS fields all "too big, use LBA".
        e[1..4].copy_from_slice(&[0xFE, 0xFF, 0xFF]);
        e[4] = kind;
        e[5..8].copy_from_slice(&[0xFE, 0xFF, 0xFF]);
        e[8..12].copy_from_slice(&(lba as u32).to_le_bytes());
        e[12..16].copy_from_slice(&(sectors as u32).to_le_bytes());
    };
    entry(&mut mbr, 0, boot_type, FIRST_LBA, BOOT_SECTORS);
    entry(&mut mbr, 1, KOS_PART_TYPE, kos_lba, kos_sectors);
    mbr[510] = 0x55;
    mbr[511] = 0xAA;

    let mut image = vec![0u8; ((kos_lba + kos_sectors) * SECTOR) as usize];
    image[..512].copy_from_slice(&mbr);
    image[(FIRST_LBA * SECTOR) as usize..][..boot.len()].copy_from_slice(&boot);
    image[(kos_lba * SECTOR) as usize..].copy_from_slice(&kos);
    fs::write(out, &image)?;
    println!("{out}: {} MiB; KOS's disk ({disk}) is partition 2", image.len() / (1024 * 1024));
    Ok(())
}

fn main() -> io::Result<()> {
    let args: Vec<String> = std::env::args().collect();
    if args.len() == 5 && args[1] == "--put" {
        return put(&args[2], &args[3], &args[4]);
    }
    if args.len() == 5 && args[1] == "--sdcard" {
        return sdcard(&args[2], &args[3], &args[4]);
    }
    if args.len() < 3 {
        eprintln!("usage: kos-mkdisk <image> <size-MiB> <dir>...\n       kos-mkdisk --put <image> <dir> <dest>\n       kos-mkdisk --sdcard <card-image> <boot-dir> <kos-disk-image>");
        exit(2);
    }
    let image = &args[1];
    let size_mib: u64 = args[2].parse().expect("size must be a number of MiB");

    let file = OpenOptions::new().read(true).write(true).create(true).truncate(true).open(image)?;
    file.set_len(size_mib * 1024 * 1024)?;
    let mut storage = StdIoWrapper::new(file);
    fatfs::format_volume(&mut storage, FormatVolumeOptions::new().volume_label(*b"KOS        ")).map_err(fat_err)?;

    let fs = FileSystem::new(storage, FsOptions::new()).map_err(fat_err)?;
    println!("{image} ({size_mib} MiB, {:?}):", fs.fat_type());
    for dir in &args[3..] {
        copy_tree(Path::new(dir), &fs.root_dir(), 0)?;
    }
    fs.unmount().map_err(fat_err)?;
    Ok(())
}
