use core::sync::atomic::{AtomicBool, Ordering};

use crate::{println, sections::{__text_end, __text_start}};

pub const BACKTRACE_SIZE: usize = 24;
const KERNEL_BASE: usize = 0xFFFF_FF80_0000_0000;

#[repr(C)]
struct StackFrame {
    prev_fp: usize,
    ret_adr: usize,
}

pub unsafe fn backtrace(fp: usize) {
    static BUSY: AtomicBool = AtomicBool::new(false);
    if BUSY.swap(true, Ordering::AcqRel) { println!("backtrace (faulted)"); return; }
    let mut fp = fp;
    println!("backtrace:");
    for i in 0..BACKTRACE_SIZE {
        if fp == 0 || fp % 8 != 0 { break; }
        if fp < KERNEL_BASE || fp % 16 != 0 { break; }
        let frame = unsafe { &*(fp as *const StackFrame) };
        let text = unsafe { (&raw const __text_start as usize)..(&raw const __text_end as usize) };
        if !text.contains(&frame.ret_adr) { break; }
        println!("#{:02}     0x{:016x}", i, frame.ret_adr);
        let next = frame.prev_fp;
        if next <= fp { break; }
        fp = next;
    }
    BUSY.store(false, Ordering::Release);
}
