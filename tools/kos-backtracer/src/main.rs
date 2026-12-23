use std::{env, io::{self, BufRead}};
use addr2line::Loader;

fn main() -> Result<(), Box<dyn std::error::Error>> {
    let path = env::args().nth(1).unwrap_or("../../target/aarch64-unknown-none/release/kos-kernel".to_string());
    let loader = Loader::new(path)?;
    let stdin = io::stdin();
    for line in stdin.lock().lines() {
        println!();
        let line = line?;
        let line = line.trim();
        if line.is_empty() { continue; }
        let mut parts = line.split_whitespace();
        let frame_label = match parts.next() {
            Some(label) if label.starts_with("#") => label,
            _ => continue,
        };
        let addr_str = match parts.next() {
            Some(s) => s.trim_start_matches("0x"),
            None => continue,
        };
        let raw_addr = match u64::from_str_radix(addr_str, 16) {
            Ok(v) => v,
            Err(_) => {
                eprintln!("skipping invalid address on line: {}", line);
                continue;
            }
        };
        let call_addr = raw_addr.saturating_sub(4);
        println!("{} 0x{:016x} (lookup 0x{:016x}):", frame_label, raw_addr, call_addr);
        let mut frames = loader.find_frames(call_addr)?;
        let mut found_any = false;
        while let Some(frame) = frames.next()? {
            found_any = true;
            let func_name = match frame.function {
                Some(func) => func.demangle()?.into_owned(),
                None => "??".to_string(),
            };
            let file = frame
                .location
                .as_ref()
                .and_then(|loc| loc.file)
                .unwrap_or("??");
            let line_num = frame
                .location
                .as_ref()
                .and_then(|loc| loc.line)
                .map(|l| l.to_string())
                .unwrap_or_else(|| "?".to_string());
            println!("    {func_name}");
            println!("      at {file}:{line_num}");
        }
        if !found_any {
            println!("    ??");
            println!("      at ??:?");
        }
    }
    Ok(())
}
