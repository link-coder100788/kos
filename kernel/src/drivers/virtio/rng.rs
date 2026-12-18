use core::sync::atomic::{AtomicBool, Ordering};

use crate::{arch::timer, drivers::virtio::mmio::{Device, VirtQueue, find_devices}, mm::{frame, layout::phys_to_virt}, std::lock::irq_mutex::IrqMutex};

const DEVICE_ID: u32 = 4;
const QUEUE_SIZE: u16 = 1;
/// The most one read asks for
const MAX_READ: usize = 4096;
/// How long a read waits for the device
const TIMEOUT_MS: u64 = 1000;

struct Rng {
    dev: Device,
    queue: VirtQueue,
    buffer: usize,
}

static RNG: IrqMutex<Option<Rng>> = IrqMutex::new(None);
static PRESENT: AtomicBool = AtomicBool::new(false);

pub fn init() {
    let Some(dev) = find_devices(DEVICE_ID).next() else { return };
    if !dev.begin_init(0) {
        log::warn!("virtio-rng at slot {} rejected our features", dev.slot());
        return
    }
    let (Some(queue), Some(buffer)) = (VirtQueue::new(&dev, 0, QUEUE_SIZE), frame::alloc_zeroed()) else {
        log::warn!("virtio-rng: no memory for its queue");
        return
    };
    dev.finish_init();
    *RNG.lock() = Some(Rng { dev, queue, buffer });
    PRESENT.store(true, Ordering::Release);
    log::info!("virtio-rng at slot {}", dev.slot());
}

pub fn present() -> bool {
    PRESENT.load(Ordering::Acquire)
}

pub fn read(buf: &mut [u8]) -> bool {
    let mut rng = RNG.lock();
    let Some(rng) = rng.as_mut() else { return false };
    for chunk in buf.chunks_mut(MAX_READ) {
        let mut filled = 0;
        while filled < chunk.len() {
            let want = chunk.len() - filled;
            rng.queue.set_writable_buffer(0, rng.buffer, want as u32);
            rng.queue.make_available(0);
            rng.queue.notify(&rng.dev, 0);
            let deadline = timer::deadline_after_ms(TIMEOUT_MS);
            let got = loop {
                if let Some((_, len)) = rng.queue.pop_used() { break len as usize; }
                if timer::now() >= deadline {
                    log::error!("virtio-rng: no answer in {} ms", TIMEOUT_MS);
                    return false;
                }
                core::hint::spin_loop();
            };
            let got = got.min(want);
            let src = unsafe { core::slice::from_raw_parts(phys_to_virt(rng.buffer) as *const u8, got) };
            chunk[filled..filled + got].copy_from_slice(src);
            filled += got;
        }
    }
    true
}

#[cfg(feature = "test")]
pub mod tests {
    fn test_virtio_rng_gives_different_bytes() {
        if !super::present() {
            log::info!("no virtio-rng device: skipped");
            return;
        }
        let (mut a, mut b) = ([0u8; 32], [0u8; 32]);
        assert!(super::read(&mut a));
        assert!(super::read(&mut b));
        assert_ne!(a, [0u8; 32]);
        assert_ne!(a, b);
        // More than one buffer's worth, in pieces.
        let mut big = alloc::vec![0u8; super::MAX_READ + 100];
        assert!(super::read(&mut big));
        assert_ne!(&big[super::MAX_READ..], &[0u8; 100][..]);
    }

    pub fn run() {
        crate::test::run_all(&[&test_virtio_rng_gives_different_bytes]);
    }
}
