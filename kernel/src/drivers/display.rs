//! The screen: one XRGB8888 framebuffer in physically contiguous frames,
//! scanned out by whichever display device QEMU has. virtio-gpu wins if
//! both are present; ramfb is the fallback. Draw into `pixels()`, then
//! `flush` what changed (ramfb scans the buffer by itself, virtio-gpu has
//! to be told). `set_mode` changes the resolution while running.
//!
//! On a Raspberry Pi 5 the firmware owns the screen: it hands out a
//! framebuffer of its own (`mailbox::allocate_framebuffer`) and scans it
//! out to HDMI. KOS keeps drawing into its own buffer, and `flush` copies
//! what changed into the firmware's, which it maps uncached so the copy
//! reaches the screen without cache maintenance.

use core::sync::atomic::{AtomicU8, AtomicUsize, Ordering};
use super::ramfb;
use super::virtio::gpu;
use crate::mm::frame;
use crate::mm::layout::{phys_to_virt, PAGE_SIZE};

const BPP: usize = 4;
/// Neither device takes more than this; it keeps a bad setting from
/// asking for all of memory.
const MAX_SIDE: usize = 4096;

// The current mode. Width is 0 until there's a framebuffer, which makes
// drawing a no-op (e.g. a panic before the UI starts).
static WIDTH: AtomicUsize = AtomicUsize::new(0);
static HEIGHT: AtomicUsize = AtomicUsize::new(0);
/// Physical address of the framebuffer.
static FB_PHYS: AtomicUsize = AtomicUsize::new(0);

const NONE: u8 = 0;
const RAMFB: u8 = 1;
const VIRTIO_GPU: u8 = 2;
const FIRMWARE: u8 = 3;
static BACKEND: AtomicU8 = AtomicU8::new(NONE);

pub fn width() -> usize {
    WIDTH.load(Ordering::Acquire)
}

pub fn height() -> usize {
    HEIGHT.load(Ordering::Acquire)
}

fn stride() -> usize {
    width() * BPP
}

fn pages_for(width: usize, height: usize) -> usize {
    (width * height * BPP).div_ceil(PAGE_SIZE)
}

/// A zeroed framebuffer for `width` x `height`: its physical address.
fn alloc_framebuffer(width: usize, height: usize) -> Result<usize, &'static str> {
    if width == 0 || height == 0 || width > MAX_SIDE || height > MAX_SIDE {
        return Err("unsupported resolution");
    }
    let pages = pages_for(width, height);
    let phys = frame::alloc_contiguous(pages).ok_or("not enough memory for the framebuffer")?;
    unsafe { core::ptr::write_bytes(phys_to_virt(phys) as *mut u8, 0, pages * PAGE_SIZE) };
    Ok(phys)
}

/// Finds a display device and has it show a `width` x `height` screen.
/// Returns the device's name.
pub fn init(width: usize, height: usize) -> Result<&'static str, &'static str> {
    let phys = alloc_framebuffer(width, height)?;
    #[cfg(feature = "pi5")]
    let (backend, name) = match firmware::set_mode(width, height) {
        Ok(()) => (FIRMWARE, "the firmware's framebuffer"),
        Err(e) => {
            free_framebuffer(phys, width, height);
            return Err(e);
        }
    };
    #[cfg(not(feature = "pi5"))]
    let (backend, name) = match gpu::init(phys, width as u32, height as u32) {
        Ok(()) => (VIRTIO_GPU, "virtio-gpu"),
        Err(gpu_err) => match ramfb::init(phys, width as u32, height as u32, (width * BPP) as u32) {
            Ok(()) => (RAMFB, "ramfb"),
            Err(ramfb_err) => {
                log::warn!("virtio-gpu: {}", gpu_err);
                free_framebuffer(phys, width, height);
                return Err(ramfb_err);
            }
        },
    };
    FB_PHYS.store(phys, Ordering::Release);
    HEIGHT.store(height, Ordering::Release);
    WIDTH.store(width, Ordering::Release);
    BACKEND.store(backend, Ordering::Release);
    Ok(name)
}

fn free_framebuffer(phys: usize, width: usize, height: usize) {
    for page in 0..pages_for(width, height) {
        frame::free(phys + page * PAGE_SIZE);
    }
}

/// Switches the screen to `width` x `height`, with a new (black)
/// framebuffer. Only the UI task may call this, as it's the one drawing.
pub fn set_mode(width: usize, height: usize) -> Result<(), &'static str> {
    let (old_w, old_h, old_phys) = (self::width(), self::height(), FB_PHYS.load(Ordering::Acquire));
    if (width, height) == (old_w, old_h) {
        return Ok(());
    }
    let phys = alloc_framebuffer(width, height)?;
    let switched = match BACKEND.load(Ordering::Acquire) {
        VIRTIO_GPU => gpu::set_mode(phys, width as u32, height as u32),
        RAMFB => ramfb::init(phys, width as u32, height as u32, (width * BPP) as u32),
        #[cfg(feature = "pi5")]
        FIRMWARE => firmware::set_mode(width, height),
        _ => Err("no display"),
    };
    if let Err(e) = switched {
        free_framebuffer(phys, width, height);
        return Err(e);
    }
    // Shrink first, so a panic screen drawn meanwhile stays inside both.
    WIDTH.store(width.min(old_w), Ordering::Release);
    HEIGHT.store(height.min(old_h), Ordering::Release);
    FB_PHYS.store(phys, Ordering::Release);
    HEIGHT.store(height, Ordering::Release);
    WIDTH.store(width, Ordering::Release);
    free_framebuffer(old_phys, old_w, old_h);
    log::info!("display now {}x{}", width, height);
    Ok(())
}

/// The whole framebuffer as pixels, row by row. Only the UI task (and the
/// panic screen, when nothing else runs) draws to it.
pub fn pixels() -> &'static mut [u32] {
    let fb = phys_to_virt(FB_PHYS.load(Ordering::Acquire)) as *mut u32;
    unsafe { core::slice::from_raw_parts_mut(fb, width() * height()) }
}

/// Puts the given part of the framebuffer on screen.
pub fn flush(x: usize, y: usize, w: usize, h: usize) {
    match BACKEND.load(Ordering::Acquire) {
        VIRTIO_GPU if w > 0 && h > 0 => gpu::flush(x as u32, y as u32, w as u32, h as u32, stride() as u32),
        #[cfg(feature = "pi5")]
        FIRMWARE => firmware::copy(x, y, w, h),
        _ => {}
    }
}

/// Puts the whole framebuffer on screen from a fault handler: gives up
/// instead of waiting if the display is busy.
pub fn flush_for_panic() {
    match BACKEND.load(Ordering::Acquire) {
        VIRTIO_GPU => gpu::try_flush(0, 0, width() as u32, height() as u32, stride() as u32),
        #[cfg(feature = "pi5")]
        FIRMWARE => firmware::copy(0, 0, width(), height()),
        _ => {}
    }
}

/// The Pi's firmware framebuffer, which `flush` copies KOS's into.
#[cfg(feature = "pi5")]
mod firmware {
    use core::sync::atomic::{AtomicBool, AtomicU64, AtomicUsize, Ordering};
    use crate::arch::mmu::MapFlags;
    use crate::drivers::mailbox;
    use crate::mm::layout::{phys_to_virt, RAM_START};

    const BLOCK: usize = 2 * 1024 * 1024;
    /// Its kernel address (0 = none yet), row pitch, bytes per pixel (2
    /// or 4), whether its pixels have red and blue swapped from KOS's, and
    /// where KOS's screen starts in it (centred when it's bigger).
    static VIRT: AtomicUsize = AtomicUsize::new(0);
    static PITCH: AtomicUsize = AtomicUsize::new(0);
    static BYTES: AtomicUsize = AtomicUsize::new(4);
    static SWAP: AtomicBool = AtomicBool::new(false);
    static ORIGIN: AtomicUsize = AtomicUsize::new(0);
    /// Which 2 MiB blocks of the first GiB are mapped already: a new mode's
    /// buffer may land on some of the old one's.
    static MAPPED: [AtomicU64; 8] = [const { AtomicU64::new(0) }; 8];

    /// The firmware's screen: its size in pixels, once it's been handed out.
    static SCREEN_W: AtomicUsize = AtomicUsize::new(0);
    static SCREEN_H: AtomicUsize = AtomicUsize::new(0);

    /// Puts KOS's `width` x `height` screen in the middle of the firmware's.
    ///
    /// The Pi 5's firmware screen is fixed (see `mailbox::allocate_framebuffer`),
    /// and releasing it leaves nothing to allocate again, so it's asked for
    /// once and kept: a new mode only moves KOS's screen within it.
    pub fn set_mode(width: usize, height: usize) -> Result<(), &'static str> {
        if VIRT.load(Ordering::Acquire) == 0 {
            allocate()?;
        }
        let (screen_w, screen_h) = (SCREEN_W.load(Ordering::Acquire), SCREEN_H.load(Ordering::Acquire));
        if width > screen_w || height > screen_h {
            return Err("bigger than the firmware's screen");
        }
        let (pitch, bytes) = (PITCH.load(Ordering::Acquire), BYTES.load(Ordering::Acquire));
        let virt = VIRT.load(Ordering::Acquire);
        // Black around the new screen, not what the old one left.
        unsafe { core::ptr::write_bytes(virt as *mut u8, 0, pitch * screen_h) };
        ORIGIN.store((screen_h - height) / 2 * pitch + (screen_w - width) / 2 * bytes, Ordering::Release);
        Ok(())
    }

    /// Gets the firmware's screen and maps it.
    fn allocate() -> Result<(), &'static str> {
        let fb = mailbox::allocate_framebuffer(super::width().max(1), super::height().max(1))?;
        let bytes = match fb.depth {
            16 => 2,
            32 => 4,
            _ => return Err("the firmware's screen is neither 16 nor 32 bits per pixel"),
        };
        if fb.phys + fb.size > RAM_START || fb.pitch < fb.width * bytes || fb.pitch * fb.height > fb.size {
            log::warn!("firmware screen {}x{} (pitch {}, {} bytes at {:#x})",
                fb.width, fb.height, fb.pitch, fb.size, fb.phys);
            return Err("the firmware's framebuffer is somewhere KOS can't use");
        }
        let mut block = fb.phys & !(BLOCK - 1);
        while block < fb.phys + fb.size {
            let (word, bit) = (block / BLOCK / 64, 1u64 << (block / BLOCK % 64));
            if MAPPED[word].fetch_or(bit, Ordering::AcqRel) & bit == 0 {
                crate::mm::vm::map_kernel(block, block + BLOCK, MapFlags::UNCACHED, "firmware framebuffer");
            }
            block += BLOCK;
        }
        SCREEN_W.store(fb.width, Ordering::Release);
        SCREEN_H.store(fb.height, Ordering::Release);
        PITCH.store(fb.pitch, Ordering::Release);
        BYTES.store(bytes, Ordering::Release);
        SWAP.store(fb.rgb, Ordering::Release);
        VIRT.store(phys_to_virt(fb.phys), Ordering::Release);
        Ok(())
    }

    /// Copies part of KOS's framebuffer to the screen.
    pub fn copy(x: usize, y: usize, w: usize, h: usize) {
        let (width, height) = (super::width(), super::height());
        let virt = VIRT.load(Ordering::Acquire);
        if virt == 0 || x >= width || y >= height {
            return;
        }
        let (w, h) = (w.min(width - x), h.min(height - y));
        let (pitch, bytes, swap) = (PITCH.load(Ordering::Acquire), BYTES.load(Ordering::Acquire), SWAP.load(Ordering::Acquire));
        let dst = virt + ORIGIN.load(Ordering::Acquire);
        let src = super::pixels();
        for row in y..y + h {
            let from = &src[row * width + x..][..w];
            let at = dst + row * pitch + x * bytes;
            unsafe {
                if bytes == 2 {
                    // RGB565.
                    let to = at as *mut u16;
                    for (i, &p) in from.iter().enumerate() {
                        let (r, g, b) = (p >> 16 & 0xFF, p >> 8 & 0xFF, p & 0xFF);
                        to.add(i).write_volatile((r >> 3 << 11 | g >> 2 << 5 | b >> 3) as u16);
                    }
                } else if swap {
                    let to = at as *mut u32;
                    for (i, &p) in from.iter().enumerate() {
                        let p = p & 0xFF00 | (p >> 16) & 0xFF | (p & 0xFF) << 16;
                        to.add(i).write_volatile(p);
                    }
                } else {
                    core::ptr::copy_nonoverlapping(from.as_ptr(), at as *mut u32, w);
                }
            }
        }
    }
}

pub fn put_pixel(x: usize, y: usize, color: u32) {
    let w = width();
    if x >= w || y >= height() {
        return;
    }
    unsafe {
        let px = (phys_to_virt(FB_PHYS.load(Ordering::Acquire)) as *mut u32).add(y * w + x);
        core::ptr::write_volatile(px, color);
    }
}

pub fn clear(color: u32) {
    for y in 0..height() {
        for x in 0..width() {
            put_pixel(x, y, color);
        }
    }
}
