//! What the CPU can do, for programs: Linux's AT_HWCAP and AT_HWCAP2 bits
//! (the same numbering, so software written for Linux on AArch64 reads
//! them as it would there), worked out from the CPU's ID registers. A JIT
//! (HotSpot's) chooses the instructions it generates from them: LSE
//! atomics, CRC32, AES, SHA and so on.
//!
//! Left out on purpose, whatever the CPU has: SVE and SVE2 (programs would
//! need the kernel to turn SVE on for EL0 and to save its bigger registers
//! on every switch, which KOS doesn't), pointer authentication (KOS sets
//! no keys) and the bits about the kernel itself (EVTSTRM, CPUID).

use core::arch::asm;

macro_rules! read_id {
    ($reg:literal) => {{
        let v: u64;
        unsafe { asm!(concat!("mrs {0}, ", $reg), out(reg) v, options(nomem, nostack)) };
        v
    }};
}

/// Field `shift` (4 bits) of an ID register, unsigned.
fn field(reg: u64, shift: u32) -> u64 {
    (reg >> shift) & 0xf
}

/// (AT_HWCAP, AT_HWCAP2) for this CPU.
pub fn hwcaps() -> (u64, u64) {
    let isar0 = read_id!("id_aa64isar0_el1");
    let isar1 = read_id!("id_aa64isar1_el1");
    let pfr0 = read_id!("id_aa64pfr0_el1");
    let mut cap = 0u64;
    let mut set = |bit: u32, present: bool| {
        if present {
            cap |= 1 << bit;
        }
    };
    // FP and AdvSIMD: 0xf means not there, 1 means with half precision.
    let fp = field(pfr0, 16);
    let simd = field(pfr0, 20);
    set(0, fp != 0xf); // FP
    set(1, simd != 0xf); // ASIMD
    set(3, field(isar0, 4) >= 1); // AES
    set(4, field(isar0, 4) >= 2); // PMULL
    set(5, field(isar0, 8) >= 1); // SHA1
    set(6, field(isar0, 12) >= 1); // SHA2
    set(7, field(isar0, 16) >= 1); // CRC32
    set(8, field(isar0, 20) >= 2); // ATOMICS (LSE)
    set(9, fp == 1); // FPHP
    set(10, simd == 1); // ASIMDHP
    set(12, field(isar0, 28) >= 1); // ASIMDRDM
    set(13, field(isar1, 12) >= 1); // JSCVT
    set(14, field(isar1, 16) >= 1); // FCMA
    set(15, field(isar1, 20) >= 1); // LRCPC
    set(16, field(isar1, 0) >= 1); // DCPOP
    set(17, field(isar0, 32) >= 1); // SHA3
    set(18, field(isar0, 36) >= 1); // SM3
    set(19, field(isar0, 40) >= 1); // SM4
    set(20, field(isar0, 44) >= 1); // ASIMDDP
    set(21, field(isar0, 12) >= 2); // SHA512
    set(23, field(isar0, 48) >= 1); // ASIMDFHM
    set(24, field(pfr0, 48) >= 1); // DIT
    set(26, field(isar1, 20) >= 2); // ILRCPC
    set(27, field(isar0, 52) >= 1); // FLAGM
    set(29, field(isar1, 36) >= 1); // SB
    let mut cap2 = 0u64;
    if field(isar1, 0) >= 2 {
        cap2 |= 1 << 0; // DCPODP
    }
    if field(isar0, 52) >= 2 {
        cap2 |= 1 << 7; // FLAGM2
    }
    if field(isar0, 60) >= 1 {
        cap2 |= 1 << 16; // RNG
    }
    (cap, cap2)
}
