//! Device drivers.

pub mod display;
pub mod dma;
pub mod fw_cfg;
pub mod input;
#[cfg(feature = "pi5")]
pub mod led;
#[cfg(feature = "pi5")]
pub mod mailbox;
pub mod panic_screen;
pub mod ramfb;
#[cfg(feature = "pi5")]
pub mod rng200;
#[cfg(feature = "pi5")]
pub mod rp1;
#[cfg(feature = "pi5")]
pub mod gem;
pub mod rtc;
pub mod uart;
pub mod usb;
pub mod virtio;
#[cfg(feature = "pi5")]
pub mod sdhci;

/// A disk: something that reads and writes 512-byte sectors.
pub trait BlockDevice: Send {
    fn read_sector(&self, sector: u64, buf: &mut [u8; 512]) -> bool;
    fn write_sector(&self, sector: u64, buf: &[u8; 512]) -> bool;
    fn capacity_sectors(&self) -> u64;

    /// Reads `buf.len() / 512` sectors, from `sector` on. A device that
    /// can moves them in fewer requests than one each.
    fn read_sectors(&self, sector: u64, buf: &mut [u8]) -> bool {
        buf.chunks_exact_mut(512).zip(sector..).all(|(b, s)| self.read_sector(s, b.try_into().unwrap()))
    }

    /// Writes `buf.len() / 512` sectors, from `sector` on.
    fn write_sectors(&self, sector: u64, buf: &[u8]) -> bool {
        buf.chunks_exact(512).zip(sector..).all(|(b, s)| self.write_sector(s, b.try_into().unwrap()))
    }
}

/// The disk the filesystem is on (fs_task owns it).
pub type Disk = alloc::boxed::Box<dyn BlockDevice>;

impl BlockDevice for virtio::blk::BlkDevice {
    fn read_sector(&self, sector: u64, buf: &mut [u8; 512]) -> bool { self.read_sector(sector, buf) }
    fn write_sector(&self, sector: u64, buf: &[u8; 512]) -> bool { self.write_sector(sector, buf) }
    fn capacity_sectors(&self) -> u64 { self.capacity_sectors() }
    fn read_sectors(&self, sector: u64, buf: &mut [u8]) -> bool { self.read_sectors(sector, buf) }
    fn write_sectors(&self, sector: u64, buf: &[u8]) -> bool { self.write_sectors(sector, buf) }
}

/// Part of a disk, e.g. one partition of an SD card.
pub struct Partition {
    pub disk: Disk,
    pub start: u64,
    pub sectors: u64,
}

impl BlockDevice for Partition {
    fn read_sector(&self, sector: u64, buf: &mut [u8; 512]) -> bool {
        sector < self.sectors && self.disk.read_sector(self.start + sector, buf)
    }
    fn write_sector(&self, sector: u64, buf: &[u8; 512]) -> bool {
        sector < self.sectors && self.disk.write_sector(self.start + sector, buf)
    }
    fn capacity_sectors(&self) -> u64 { self.sectors }
    fn read_sectors(&self, sector: u64, buf: &mut [u8]) -> bool {
        sector + (buf.len() / 512) as u64 <= self.sectors && self.disk.read_sectors(self.start + sector, buf)
    }
    fn write_sectors(&self, sector: u64, buf: &[u8]) -> bool {
        sector + (buf.len() / 512) as u64 <= self.sectors && self.disk.write_sectors(self.start + sector, buf)
    }
}
