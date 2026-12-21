//! FAT32 filesystem backend using the `fatfs` crate over your existing
//! BlkDevice. Requires in Cargo.toml:
//!   fatfs = { version = "0.3.6", default-features = false, features = ["alloc", "lfn"] }
//!
//! On mount, this peeks at the raw boot-sector signature (bytes 510-511 ==
//! 0x55 0xAA) via a direct sector-0 read *before* constructing any fatfs
//! types, then either mounts or formats accordingly -- done this way
//! because fatfs::FileSystem::new() consumes its storage by value and does
//! not hand it back on error, so "try mount, reformat on failure" isn't
//! possible with the same storage handle. Peeking first avoids ever needing
//! that.

use alloc::boxed::Box;
use alloc::collections::BTreeMap;
use alloc::string::String;
use alloc::vec;
use alloc::vec::Vec;
use fatfs::{IoBase, IoError, Read as FatRead, Seek as FatSeek, SeekFrom, Write as FatWrite};
use crate::filesys::backend::{join_path, DirEntryInfo, FsBackend, FsError};
use crate::println;
use crate::drivers::Disk;

#[derive(Debug)]
pub struct BlkIoError;

/// Adapts the disk's 512-byte sectors into the byte-range Read/Write/Seek
/// that fatfs expects, through a cache.
///
/// fatfs reads in small pieces (a FAT entry, a directory entry, a
/// cluster) and reads the same FAT and directory sectors over and over;
/// sent to the disk as they come, each would be a request of its own, and
/// a request costs a trip out of the VM (under hvf, many microseconds).
/// So the disk is read in `BLOCK`-byte blocks, kept in an LRU cache, and a
/// miss reads `READ_AHEAD` blocks at once, since files are mostly read
/// from start to end. Writes go to the disk at once (write-through) as
/// well as the cache, so the disk is always up to date.
pub struct BlkStorage {
    blk: Disk,
    pos: u64,
    capacity_bytes: u64,
    cache: BlockCache,
}

/// Bytes in a cached block: 8 sectors.
const BLOCK: usize = 4096;
const SECTORS_PER_BLOCK: u64 = (BLOCK / 512) as u64;
/// Blocks read by one miss: 64 KiB.
const READ_AHEAD: u64 = 16;
/// Blocks the cache holds at most: 16 MiB.
const CACHE_BLOCKS: usize = 4096;

struct BlockCache {
    /// Block number -> (its bytes, when it was last used).
    blocks: BTreeMap<u64, (Box<[u8; BLOCK]>, u64)>,
    clock: u64,
}

impl BlockCache {
    /// Block `n`, if it's cached, marked as just used.
    fn get(&mut self, n: u64) -> Option<&mut [u8; BLOCK]> {
        self.clock += 1;
        let clock = self.clock;
        self.blocks.get_mut(&n).map(|(data, used)| {
            *used = clock;
            &mut **data
        })
    }

    fn insert(&mut self, n: u64, data: Box<[u8; BLOCK]>) {
        self.clock += 1;
        self.blocks.insert(n, (data, self.clock));
        if self.blocks.len() > CACHE_BLOCKS {
            // Drop the least recently used eighth at once, so the scan
            // is rare.
            let mut ages: Vec<u64> = self.blocks.values().map(|&(_, used)| used).collect();
            let (_, &mut cutoff, _) = ages.select_nth_unstable(CACHE_BLOCKS / 8);
            self.blocks.retain(|_, &mut (_, used)| used > cutoff);
        }
    }
}

impl BlkStorage {
    pub fn new(blk: Disk) -> Self {
        let capacity_bytes = blk.capacity_sectors() * 512;
        Self { blk, pos: 0, capacity_bytes, cache: BlockCache { blocks: BTreeMap::new(), clock: 0 } }
    }

    /// Blocks on the disk (the last one may be partly past its end).
    fn block_count(&self) -> u64 {
        self.capacity_bytes.div_ceil(BLOCK as u64)
    }

    /// Reads blocks `first..first + count` from the disk into the cache
    /// (all of them: a cached block is the same as the disk's).
    fn fetch(&mut self, first: u64, count: u64) -> Result<(), BlkIoError> {
        let count = count.min(self.block_count() - first);
        let sectors = (count * SECTORS_PER_BLOCK).min(self.capacity_bytes / 512 - first * SECTORS_PER_BLOCK);
        let mut buf = vec![0u8; count as usize * BLOCK];
        if !self.blk.read_sectors(first * SECTORS_PER_BLOCK, &mut buf[..sectors as usize * 512]) {
            return Err(BlkIoError);
        }
        for (i, chunk) in buf.chunks_exact(BLOCK).enumerate() {
            let n = first + i as u64;
            if self.cache.get(n).is_none() {
                self.cache.insert(n, Box::new(chunk.try_into().unwrap()));
            }
        }
        Ok(())
    }

    /// Block `n`, read from the disk (with the blocks after it) if it
    /// isn't cached.
    fn block(&mut self, n: u64) -> Result<&mut [u8; BLOCK], BlkIoError> {
        if self.cache.get(n).is_none() {
            // Read ahead, but only up to the next block already cached.
            let mut count = 1;
            while count < READ_AHEAD && n + count < self.block_count() && !self.cache.blocks.contains_key(&(n + count)) {
                count += 1;
            }
            self.fetch(n, count)?;
        }
        self.cache.get(n).ok_or(BlkIoError)
    }
}

impl IoError for BlkIoError {
    fn is_interrupted(&self) -> bool {
        false
    }

    fn new_unexpected_eof_error() -> Self {
        BlkIoError {}
    }

    fn new_write_zero_error() -> Self {
        BlkIoError {}
    }
}

impl IoBase for BlkStorage {
    type Error = BlkIoError;
}

impl FatRead for BlkStorage {
    fn read(&mut self, buf: &mut [u8]) -> Result<usize, Self::Error> {
        let len = buf.len().min(self.capacity_bytes.saturating_sub(self.pos) as usize);
        let mut done = 0;
        while done < len {
            let abs = self.pos + done as u64;
            let offset = (abs % BLOCK as u64) as usize;
            let take = (BLOCK - offset).min(len - done);
            let block = self.block(abs / BLOCK as u64)?;
            buf[done..done + take].copy_from_slice(&block[offset..offset + take]);
            done += take;
        }
        self.pos += done as u64;
        Ok(done)
    }
}

impl FatWrite for BlkStorage {
    fn write(&mut self, buf: &[u8]) -> Result<usize, Self::Error> {
        let len = buf.len().min(self.capacity_bytes.saturating_sub(self.pos) as usize);
        let mut done = 0;
        while done < len {
            let abs = self.pos + done as u64;
            let n = abs / BLOCK as u64;
            let offset = (abs % BLOCK as u64) as usize;
            let take = (BLOCK - offset).min(len - done);
            // A whole block needn't be read first; part of one does.
            if take == BLOCK && self.cache.get(n).is_none() {
                self.cache.insert(n, Box::new([0; BLOCK]));
            }
            let block = self.block(n)?;
            block[offset..offset + take].copy_from_slice(&buf[done..done + take]);
            // The sectors this touched, to the disk.
            let first = offset / 512;
            let end = (offset + take).div_ceil(512);
            let data = block[first * 512..end * 512].to_vec();
            if !self.blk.write_sectors(n * SECTORS_PER_BLOCK + first as u64, &data) {
                // The cache may now differ from the disk: forget the block.
                self.cache.blocks.remove(&n);
                return Err(BlkIoError);
            }
            done += take;
        }
        self.pos += done as u64;
        Ok(done)
    }

    fn flush(&mut self) -> Result<(), Self::Error> {
        Ok(())
    }
}

impl FatSeek for BlkStorage {
    fn seek(&mut self, pos: SeekFrom) -> Result<u64, Self::Error> {
        let new_pos: i64 = match pos {
            SeekFrom::Start(n) => n as i64,
            SeekFrom::Current(n) => self.pos as i64 + n,
            SeekFrom::End(n) => self.capacity_bytes as i64 + n,
        };
        if new_pos < 0 {
            return Err(BlkIoError);
        }
        self.pos = new_pos as u64;
        Ok(self.pos)
    }
}

pub struct FatFsBackend {
    fs: fatfs::FileSystem<BlkStorage>,
}

impl FatFsBackend {
    fn root_relative(cwd: &str, path: &str) -> String {
        join_path(cwd, path).trim_start_matches('/').into()
    }
}

impl FsBackend for FatFsBackend {
    fn mount_or_format(blk: Disk) -> Self {
        let looks_formatted = {
            let mut sector0 = [0u8; 512];
            blk.read_sector(0, &mut sector0);
            sector0[510] == 0x55 && sector0[511] == 0xAA
        };

        let mut storage = BlkStorage::new(blk);
        if !looks_formatted {
            log::warn!("no FAT boot signature; formatting a fresh volume");
            fatfs::format_volume(&mut storage, fatfs::FormatVolumeOptions::new())
                .expect("fatfs: format_volume failed");
        }

        // Boot-time only: if this fails even right after a fresh format,
        // something is fundamentally wrong with the backing device, so
        // treating it as fatal here (mirroring how BlkDevice::init()
        // failing is already fatal to fs_task) is reasonable -- this is
        // not a per-request path.
        let fs = fatfs::FileSystem::new(storage, fatfs::FsOptions::new())
            .expect("fatfs: mount failed even after format");
        log::info!("FAT volume mounted");
        FatFsBackend { fs }
    }

    fn list_dir(&mut self, cwd: &str, path: &str) -> Result<Vec<DirEntryInfo>, FsError> {
        let rel = Self::root_relative(cwd, path);
        let dir = if rel.is_empty() {
            self.fs.root_dir()
        } else {
            self.fs.root_dir().open_dir(&rel).map_err(|_| FsError::NotFound)?
        };
        let mut out = Vec::new();
        for entry in dir.iter() {
            let entry = entry.map_err(|_| FsError::Io)?;
            out.push(DirEntryInfo {
                name: entry.file_name(),
                is_dir: entry.is_dir(),
                size: entry.len() as u32,
            });
        }
        Ok(out)
    }

    fn change_dir(&mut self, cwd: &str, path: &str) -> Result<String, FsError> {
        let full = join_path(cwd, path);
        let rel = full.trim_start_matches('/');
        if !rel.is_empty() {
            self.fs.root_dir().open_dir(rel).map_err(|_| FsError::NotADirectory)?;
        }
        Ok(full)
    }

    fn read_file(&mut self, cwd: &str, path: &str) -> Result<Vec<u8>, FsError> {
        let rel = Self::root_relative(cwd, path);
        let mut file = self.fs.root_dir().open_file(&rel).map_err(|_| FsError::NotFound)?;
        // fatfs reads up to a cluster's end at a time.
        let mut data = Vec::new();
        let mut filled = 0;
        loop {
            if filled == data.len() {
                data.resize(filled + 64 * 1024, 0);
            }
            let n = file.read(&mut data[filled..]).map_err(|_| FsError::Io)?;
            if n == 0 {
                break;
            }
            filled += n;
        }
        data.truncate(filled);
        Ok(data)
    }

    fn write_file(&mut self, cwd: &str, path: &str, data: &[u8]) -> Result<(), FsError> {
        let rel = Self::root_relative(cwd, path);
        let mut file = self.fs.root_dir().create_file(&rel).map_err(|_| FsError::Io)?;
        file.truncate().map_err(|_| FsError::Io)?;
        file.write_all(data).map_err(|_| FsError::Io)?;
        Ok(())
    }

    fn mkdir(&mut self, cwd: &str, path: &str) -> Result<(), FsError> {
        let rel = Self::root_relative(cwd, path);
        self.fs.root_dir().create_dir(&rel).map_err(|_| FsError::AlreadyExists)?;
        Ok(())
    }

    fn create_file(&mut self, cwd: &str, path: &str) -> Result<(), FsError> {
        let rel = Self::root_relative(cwd, path);
        self.fs.root_dir().create_file(&rel).map_err(|_| FsError::Io)?;
        Ok(())
    }

    fn remove(&mut self, cwd: &str, path: &str) -> Result<(), FsError> {
        let rel = Self::root_relative(cwd, path);
        self.fs.root_dir().remove(&rel).map_err(|_| FsError::NotFound)?;
        Ok(())
    }

    fn rename(&mut self, cwd: &str, from: &str, to: &str) -> Result<(), FsError> {
        let (from, to) = (Self::root_relative(cwd, from), Self::root_relative(cwd, to));
        let root = self.fs.root_dir();
        root.rename(&from, &root, &to).map_err(|e| match e {
            fatfs::Error::NotFound => FsError::NotFound,
            fatfs::Error::AlreadyExists => FsError::AlreadyExists,
            fatfs::Error::NotEnoughSpace => FsError::NoSpace,
            fatfs::Error::InvalidInput | fatfs::Error::InvalidFileNameLength | fatfs::Error::UnsupportedFileNameCharacter => FsError::InvalidPath,
            _ => FsError::Io,
        })
    }
}
