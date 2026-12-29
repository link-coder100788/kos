//! AArch64-specific code: exception vectors, interrupt controller, timer,
//! PSCI, and the secondary-core entry points.

#[cfg(not(feature = "pi5"))]
core::arch::global_asm!(include_str!("boot.s"));
#[cfg(feature = "pi5")]
core::arch::global_asm!(".set PI5, 1", include_str!("boot.s"));

pub mod exceptions;
pub mod gic;
pub mod hwcap;
pub mod irq;
pub mod mmu;
pub mod psci;
pub mod smp;
pub mod stacktrace;
pub mod timer;
