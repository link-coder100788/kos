//! PSCI, the firmware interface for starting cores. QEMU's firmware is
//! reached with `hvc`; the Pi 5's (TF-A) with `smc`.

const PSCI_0_2_FN64_CPU_ON: u32 = 0xC4000003;

const PSCI_0_2_FN_SYSTEM_OFF: u32 = 0x84000008;
const PSCI_0_2_FN_SYSTEM_RESET: u32 = 0x84000009;

/// Starts core `core` at physical address `entry_point`.
#[inline]
pub unsafe fn psci_cpu_on(core: u64, entry_point: u64, context_id: u64) -> i64 {
    let result: i64;
    #[cfg(not(feature = "pi5"))]
    core::arch::asm!(
        "hvc #0",
        inout("x0") PSCI_0_2_FN64_CPU_ON as u64 => result,
        in("x1") mpidr_of(core),
        in("x2") entry_point,
        in("x3") context_id,
        options(nomem, nostack)
    );
    #[cfg(feature = "pi5")]
    core::arch::asm!(
        "smc #0",
        inout("x0") PSCI_0_2_FN64_CPU_ON as u64 => result,
        in("x1") mpidr_of(core),
        in("x2") entry_point,
        in("x3") context_id,
        options(nomem, nostack)
    );
    result
}

/// The MPIDR of core `core`: QEMU numbers its cores in affinity level 0,
/// the Pi 5's Cortex-A76s are numbered in level 1 (0x000, 0x100, ...).
fn mpidr_of(core: u64) -> u64 {
    if cfg!(feature = "pi5") { core << 8 } else { core }
}

/// This core's number, 0..CORES. Both boards leave the other affinity
/// level 0, so OR-ing levels 0 and 1 works on either (as the bootloader does).
pub fn get_core_id() -> u64 {
    let mpidr: u64;
    unsafe { core::arch::asm!("mrs {}, mpidr_el1", out(reg) mpidr, options(nomem, nostack)) };
    (mpidr & 0xFF) | ((mpidr >> 8) & 0xFF)
}

unsafe fn psci_call_noreturn(function: u32) {
    #[cfg(not(feature = "pi5"))]
    core::arch::asm!("hvc #0", in("x0") function as u64, options(nomem, nostack));
    #[cfg(feature = "pi5")]
    core::arch::asm!("smc #0", in("x0") function as u64, options(nomem, nostack));
}

/// Turns the (virtual) machine off: PSCI SYSTEM_OFF. QEMU exits.
pub fn power_off() -> ! {
    unsafe { psci_call_noreturn(PSCI_0_2_FN_SYSTEM_OFF); }
    loop { unsafe { core::arch::asm!("wfi", options(nomem, nostack)) }; }
}

pub fn reboot() -> ! {
    unsafe { psci_call_noreturn(PSCI_0_2_FN_SYSTEM_RESET); }
    loop { unsafe { core::arch::asm!("wfi", options(nomem, nostack)) }; }
}
